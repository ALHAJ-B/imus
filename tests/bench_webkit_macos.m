#import <Foundation/Foundation.h>
#import <AppKit/AppKit.h>
#import <WebKit/WebKit.h>
#import <IOKit/IOKitLib.h>

#include <arpa/inet.h>
#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <mach/processor_info.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

/*
 * Dynamic macOS Native Browser (WKWebView) + Mach Per-Core CPU + IOKit GPU Benchmark
 * Dynamically loads any exported project.analysis.json directory into graph-ui/analysis.html,
 * measuring live render/paint times, pan/zoom FPS, DOM/SVG counts, browser memory, CPU & GPU.
 * Degrades gracefully (exit 0) in headless SSH or sandboxed non-WindowServer sessions.
 */

@interface WKWebView (PrivateBench)
- (pid_t)_webProcessIdentifier;
- (pid_t)_gpuProcessIdentifier;
@end

static NSString *gRepoDir = nil;
static NSString *gExportDir = nil;
static NSString *gElkBundlePath = nil;
static NSData *gOfflineHtmlData = nil;
static int gServerSock = -1;
static uint16_t gServerPort = 0;

static const char *mime_for_path(NSString *path) {
    if ([path hasSuffix:@".html"]) return "text/html; charset=utf-8";
    if ([path hasSuffix:@".js"])   return "application/javascript; charset=utf-8";
    if ([path hasSuffix:@".json"]) return "application/json; charset=utf-8";
    if ([path hasSuffix:@".css"])  return "text/css; charset=utf-8";
    return "application/octet-stream";
}

static void handle_http_client(int client_fd) {
    @autoreleasepool {
        char buf[4096];
        ssize_t n = recv(client_fd, buf, sizeof(buf) - 1, 0);
        if (n <= 0) { close(client_fd); return; }
        buf[n] = '\0';
        char method[16] = {0}, raw_url[2048] = {0};
        if (sscanf(buf, "%15s %2047s", method, raw_url) != 2) { close(client_fd); return; }

        NSString *urlPath = [NSString stringWithUTF8String:raw_url];
        NSRange q = [urlPath rangeOfString:@"?"];
        if (q.location != NSNotFound) urlPath = [urlPath substringToIndex:q.location];
        urlPath = [urlPath stringByRemovingPercentEncoding] ?: urlPath;
        if ([urlPath containsString:@".."]) {
            const char *r = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            send(client_fd, r, strlen(r), 0);
            close(client_fd);
            return;
        }

        NSData *data = nil;
        const char *mime = "application/octet-stream";
        if ([urlPath isEqualToString:@"/ui/analysis.html"]) {
            data = gOfflineHtmlData;
            mime = "text/html; charset=utf-8";
        } else if ([urlPath isEqualToString:@"/ui/elk.bundled.js"]) {
            data = [NSData dataWithContentsOfFile:gElkBundlePath];
            mime = "application/javascript; charset=utf-8";
        } else if ([urlPath hasPrefix:@"/ui/"]) {
            NSString *p = [[gRepoDir stringByAppendingPathComponent:@"graph-ui"]
                stringByAppendingPathComponent:[urlPath substringFromIndex:4]];
            data = [NSData dataWithContentsOfFile:p];
            mime = mime_for_path(p);
        } else if ([urlPath hasPrefix:@"/export/"]) {
            NSString *p = [gExportDir stringByAppendingPathComponent:[urlPath substringFromIndex:8]];
            data = [NSData dataWithContentsOfFile:p];
            mime = mime_for_path(p);
        }

        if (!data) {
            const char *r = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            send(client_fd, r, strlen(r), 0);
            close(client_fd);
            return;
        }

        char hdr[512];
        int hlen = snprintf(
            hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %lu\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
            mime, (unsigned long)[data length]
        );
        send(client_fd, hdr, (size_t)hlen, 0);
        const uint8_t *bytes = (const uint8_t *)[data bytes];
        size_t rem = [data length], off = 0;
        while (rem > 0) {
            ssize_t w = send(client_fd, bytes + off, rem, 0);
            if (w <= 0) break;
            off += (size_t)w;
            rem -= (size_t)w;
        }
        close(client_fd);
    }
}

static void *http_server_thread(void *arg) {
    (void)arg;
    while (gServerSock >= 0) {
        struct sockaddr_in caddr;
        socklen_t clen = sizeof(caddr);
        int cfd = accept(gServerSock, (struct sockaddr *)&caddr, &clen);
        if (cfd >= 0) handle_http_client(cfd);
    }
    return NULL;
}

static bool start_http_server(void) {
    gServerSock = socket(AF_INET, SOCK_STREAM, 0);
    if (gServerSock < 0) return false;
    int yes = 1;
    setsockopt(gServerSock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(gServerSock, (struct sockaddr *)&addr, sizeof(addr)) != 0) return false;
    if (listen(gServerSock, 64) != 0) return false;
    socklen_t alen = sizeof(addr);
    getsockname(gServerSock, (struct sockaddr *)&addr, &alen);
    gServerPort = ntohs(addr.sin_port);
    pthread_t tid;
    pthread_create(&tid, NULL, http_server_thread, NULL);
    pthread_detach(tid);
    return true;
}

/* Hardware & Process Telemetry */
typedef struct {
    uint64_t ticks[32][CPU_STATE_MAX];
    natural_t count;
} CpuSnapshot;

static CpuSnapshot read_cpu_snapshot(void) {
    CpuSnapshot snap;
    memset(&snap, 0, sizeof(snap));
    natural_t cpuCount = 0;
    processor_info_array_t info = NULL;
    mach_msg_type_number_t infoCount = 0;
    if (host_processor_info(mach_host_self(), PROCESSOR_CPU_LOAD_INFO, &cpuCount, &info, &infoCount) == KERN_SUCCESS && info) {
        snap.count = cpuCount > 32 ? 32 : cpuCount;
        for (natural_t i = 0; i < snap.count; i++) {
            for (int s = 0; s < CPU_STATE_MAX; s++) {
                snap.ticks[i][s] = (uint64_t)info[i * CPU_STATE_MAX + s];
            }
        }
        vm_deallocate(mach_task_self(), (vm_address_t)info, infoCount * sizeof(integer_t));
    }
    return snap;
}

typedef struct {
    double device_pct;
    double renderer_pct;
    double tiler_pct;
    double in_use_mem_mb;
} GpuSample;

static GpuSample read_gpu_sample(void) {
    GpuSample g = {0};
    io_iterator_t iter = 0;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOAccelerator"), &iter) == KERN_SUCCESS) {
        io_object_t s;
        while ((s = IOIteratorNext(iter)) != 0) {
            CFMutableDictionaryRef props = NULL;
            if (IORegistryEntryCreateCFProperties(s, &props, kCFAllocatorDefault, 0) == KERN_SUCCESS && props) {
                NSDictionary *d = (__bridge_transfer NSDictionary *)props;
                NSDictionary *perf = d[@"PerformanceStatistics"];
                if (perf) {
                    g.device_pct = [perf[@"Device Utilization %"] doubleValue];
                    g.renderer_pct = [perf[@"Renderer Utilization %"] doubleValue];
                    g.tiler_pct = [perf[@"Tiler Utilization %"] doubleValue];
                    g.in_use_mem_mb = [perf[@"In use system memory"] doubleValue] / 1048576.0;
                }
            }
            IOObjectRelease(s);
        }
        IOObjectRelease(iter);
    }
    return g;
}

static pid_t find_webkit_gpu_pid(pid_t nearWebPid) {
    int count = proc_listpids(PROC_ALL_PIDS, 0, NULL, 0);
    if (count <= 0) return -1;
    pid_t *pids = calloc((size_t)count + 32, sizeof(pid_t));
    int bytes = proc_listpids(PROC_ALL_PIDS, 0, pids, (count + 32) * (int)sizeof(pid_t));
    int n = bytes / (int)sizeof(pid_t);
    uid_t myuid = getuid();
    pid_t best = -1;
    int bestDist = 100000000;
    for (int i = 0; i < n; i++) {
        if (pids[i] <= 0) continue;
        struct proc_bsdinfo bsd;
        if (proc_pidinfo(pids[i], PROC_PIDTBSDINFO, 0, &bsd, sizeof(bsd)) <= 0) continue;
        if (bsd.pbi_uid != myuid) continue;
        char pathbuf[PROC_PIDPATHINFO_MAXSIZE] = {0};
        proc_pidpath(pids[i], pathbuf, sizeof(pathbuf));
        if (strstr(pathbuf, "com.apple.WebKit.GPU") != NULL) {
            int dist = nearWebPid > 0 ? abs(pids[i] - nearWebPid) : 0;
            if (dist < bestDist) { bestDist = dist; best = pids[i]; }
        }
    }
    free(pids);
    return best;
}

static NSDictionary *sample_proc_mem(pid_t webPid, pid_t gpuPid) {
    double webRss = 0, webFoot = 0, webPeak = 0, gpuRss = 0, gpuFoot = 0;
    struct rusage_info_v4 ri;
    if (webPid > 0 && proc_pid_rusage(webPid, RUSAGE_INFO_V4, (rusage_info_t *)&ri) == 0) {
        webRss = ri.ri_resident_size / 1048576.0;
        webFoot = ri.ri_phys_footprint / 1048576.0;
        webPeak = ri.ri_lifetime_max_phys_footprint / 1048576.0;
    }
    if (gpuPid > 0 && proc_pid_rusage(gpuPid, RUSAGE_INFO_V4, (rusage_info_t *)&ri) == 0) {
        gpuRss = ri.ri_resident_size / 1048576.0;
        gpuFoot = ri.ri_phys_footprint / 1048576.0;
    }
    return @{
        @"web_rss_mb": @(round(webRss * 100.0) / 100.0),
        @"web_footprint_mb": @(round(webFoot * 100.0) / 100.0),
        @"web_peak_footprint_mb": @(round(webPeak * 100.0) / 100.0),
        @"gpu_rss_mb": @(round(gpuRss * 100.0) / 100.0),
        @"gpu_footprint_mb": @(round(gpuFoot * 100.0) / 100.0)
    };
}

typedef struct {
    bool active;
    CpuSnapshot start_cpu;
    double max_gpu_dev;
    double sum_gpu_dev;
    double max_gpu_rend;
    double sum_gpu_rend;
    double max_gpu_tiler;
    double max_gpu_mem_mb;
    size_t gpu_samples;
} TelemetryWindow;

static TelemetryWindow gTelem = {0};
static pthread_mutex_t gTelemLock = PTHREAD_MUTEX_INITIALIZER;

static void start_telemetry(void) {
    pthread_mutex_lock(&gTelemLock);
    memset(&gTelem, 0, sizeof(gTelem));
    gTelem.start_cpu = read_cpu_snapshot();
    gTelem.active = true;
    pthread_mutex_unlock(&gTelemLock);
}

static NSDictionary *stop_telemetry(void) {
    pthread_mutex_lock(&gTelemLock);
    gTelem.active = false;
    CpuSnapshot end_cpu = read_cpu_snapshot();
    TelemetryWindow snap = gTelem;
    pthread_mutex_unlock(&gTelemLock);

    NSMutableArray *corePcts = [NSMutableArray array];
    for (natural_t i = 0; i < snap.start_cpu.count; i++) {
        uint64_t u = end_cpu.ticks[i][CPU_STATE_USER] - snap.start_cpu.ticks[i][CPU_STATE_USER];
        uint64_t s = end_cpu.ticks[i][CPU_STATE_SYSTEM] - snap.start_cpu.ticks[i][CPU_STATE_SYSTEM];
        uint64_t n = end_cpu.ticks[i][CPU_STATE_NICE] - snap.start_cpu.ticks[i][CPU_STATE_NICE];
        uint64_t idl = end_cpu.ticks[i][CPU_STATE_IDLE] - snap.start_cpu.ticks[i][CPU_STATE_IDLE];
        uint64_t tot = u + s + n + idl;
        double pct = tot > 0 ? (100.0 * (double)(u + s + n) / (double)tot) : 0.0;
        [corePcts addObject:@(round(pct * 10.0) / 10.0)];
    }
    size_t gs = snap.gpu_samples > 0 ? snap.gpu_samples : 1;
    return @{
        @"per_core_cpu_pct": corePcts,
        @"gpu_device_avg_pct": @(round((snap.sum_gpu_dev / gs) * 10.0) / 10.0),
        @"gpu_device_peak_pct": @(snap.max_gpu_dev),
        @"gpu_renderer_avg_pct": @(round((snap.sum_gpu_rend / gs) * 10.0) / 10.0),
        @"gpu_renderer_peak_pct": @(snap.max_gpu_rend),
        @"gpu_tiler_peak_pct": @(snap.max_gpu_tiler),
        @"gpu_in_use_mem_peak_mb": @(round(snap.max_gpu_mem_mb * 10.0) / 10.0)
    };
}

static void *gpu_sampler_thread(void *arg) {
    (void)arg;
    while (1) {
        usleep(40000);
        pthread_mutex_lock(&gTelemLock);
        bool act = gTelem.active;
        pthread_mutex_unlock(&gTelemLock);
        if (!act) continue;
        GpuSample g = read_gpu_sample();
        pthread_mutex_lock(&gTelemLock);
        if (gTelem.active) {
            gTelem.gpu_samples++;
            gTelem.sum_gpu_dev += g.device_pct;
            gTelem.sum_gpu_rend += g.renderer_pct;
            if (g.device_pct > gTelem.max_gpu_dev) gTelem.max_gpu_dev = g.device_pct;
            if (g.renderer_pct > gTelem.max_gpu_rend) gTelem.max_gpu_rend = g.renderer_pct;
            if (g.tiler_pct > gTelem.max_gpu_tiler) gTelem.max_gpu_tiler = g.tiler_pct;
            if (g.in_use_mem_mb > gTelem.max_gpu_mem_mb) gTelem.max_gpu_mem_mb = g.in_use_mem_mb;
        }
        pthread_mutex_unlock(&gTelemLock);
    }
    return NULL;
}

static id eval_js(WKWebView *wv, NSString *body, NSDictionary *args, NSTimeInterval timeoutSec) {
    __block bool done = false;
    __block id resultObj = nil;
    __block NSError *errObj = nil;
    [wv callAsyncJavaScript:body
                  arguments:args ?: @{}
                    inFrame:nil
             inContentWorld:[WKContentWorld pageWorld]
          completionHandler:^(id res, NSError *err) {
              resultObj = res;
              errObj = err;
              done = true;
          }];
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:timeoutSec];
    while (!done && [[NSDate date] compare:deadline] == NSOrderedAscending) {
        NSEvent *ev = [NSApp nextEventMatchingMask:NSEventMaskAny
                                         untilDate:[NSDate dateWithTimeIntervalSinceNow:0.005]
                                            inMode:NSDefaultRunLoopMode
                                           dequeue:YES];
        if (ev) { [NSApp sendEvent:ev]; [NSApp updateWindows]; }
    }
    if (errObj) return @{@"error": [errObj localizedDescription] ?: @"js_error"};
    if (!done) return @{@"error": @"timeout"};
    return resultObj;
}

static NSString *const kHooksJS =
@"if (!window.__imusBenchInstalled) {\n"
 "  window.__imusBenchInstalled = true;\n"
 "  window.__bm = { elk_ms: 0, svg_dom_ms: 0 };\n"
 "  const origLayout = ELK.prototype.layout;\n"
 "  ELK.prototype.layout = async function(g) {\n"
 "    const t0 = performance.now();\n"
 "    const r = await origLayout.call(this, g);\n"
 "    window.__bm.elk_ms += (performance.now() - t0);\n"
 "    return r;\n"
 "  };\n"
 "  const origRender = window.renderGraphModel;\n"
 "  window.renderGraphModel = async function(m, pt) {\n"
 "    const r0 = performance.now();\n"
 "    const e0 = window.__bm.elk_ms;\n"
 "    const out = await origRender(m, pt);\n"
 "    window.__bm.svg_dom_ms = Math.max(0, (performance.now() - r0) - (window.__bm.elk_ms - e0));\n"
 "    return out;\n"
 "  };\n"
 "  window.__waitPaint = () => new Promise(r => requestAnimationFrame(() => requestAnimationFrame(() => r(performance.now()))));\n"
 "  window.__domStats = () => {\n"
 "    const vp = document.getElementById('viewport');\n"
 "    const paths = vp.querySelectorAll('path.edge');\n"
 "    let verts = 0;\n"
 "    for (const p of paths) {\n"
 "      const d = p.getAttribute('d') || '';\n"
 "      for (let i = 0; i < d.length; i++) { const c = d.charCodeAt(i); if (c === 77 || c === 76) verts++; }\n"
 "    }\n"
 "    return {\n"
 "      nodes: app.renderedGraph?.rawNodes?.length || 0,\n"
 "      edges: app.renderedGraph?.rawEdges?.length || 0,\n"
 "      total_dom: document.querySelectorAll('*').length,\n"
 "      svg_elements: document.getElementById('canvas').querySelectorAll('*').length,\n"
 "      svg_paths: paths.length,\n"
 "      svg_vertices: verts\n"
 "    };\n"
 "  };\n"
 "  window.__frameStats = (dts) => {\n"
 "    const s = [...dts].sort((a, b) => a - b);\n"
 "    const sum = s.reduce((a, b) => a + b, 0);\n"
 "    const pct = q => s[Math.min(s.length - 1, Math.floor(q * s.length))] || 0;\n"
 "    return {\n"
 "      frames: s.length,\n"
 "      fps: Math.round((s.length * 1000 / Math.max(sum, 0.001)) * 100) / 100,\n"
 "      mean_ms: Math.round((sum / Math.max(s.length, 1)) * 100) / 100,\n"
 "      p50_ms: Math.round(pct(0.5) * 100) / 100,\n"
 "      p95_ms: Math.round(pct(0.95) * 100) / 100,\n"
 "      max_ms: Math.round((s[s.length - 1] || 0) * 100) / 100\n"
 "    };\n"
 "  };\n"
 "}\n"
 "return true;";

static NSString *const kLoadIndexJS =
@"window.__bm = { elk_ms: 0, svg_dom_ms: 0 };\n"
 "const t0 = performance.now();\n"
 "const resp = await fetch(url);\n"
 "const json = await resp.json();\n"
 "await loadJsonPayload(json, url);\n"
 "const tPaint = await window.__waitPaint();\n"
 "const avail = availableGraphsForView('REPOSITORY', null);\n"
 "return { load_to_paint_ms: Math.round((tPaint - t0) * 100) / 100, available_repo_views: avail, dom: window.__domStats() };";

static NSString *const kRenderViewJS =
@"window.__bm = { elk_ms: 0, svg_dom_ms: 0 };\n"
 "const t0 = performance.now();\n"
 "await navigateTo({ level: level, scopeId: scopeId, graphKind: graphKind }, false);\n"
 "const tDom = performance.now();\n"
 "const tPaint = await window.__waitPaint();\n"
 "return {\n"
 "  elk_layout_ms: Math.round(window.__bm.elk_ms * 100) / 100,\n"
 "  svg_dom_ms: Math.round(window.__bm.svg_dom_ms * 100) / 100,\n"
 "  paint_commit_ms: Math.round((tPaint - tDom) * 100) / 100,\n"
 "  total_render_ms: Math.round((tPaint - t0) * 100) / 100,\n"
 "  dom: window.__domStats()\n"
 "};";

static NSString *const kPanZoomJS =
@"const cv = document.getElementById('canvas');\n"
 "const saved = { ...app.transform };\n"
 "const panDts = [], zoomDts = [];\n"
 "app.panStart = { x: 700, y: 450, tx: app.transform.x, ty: app.transform.y };\n"
 "await new Promise(res => {\n"
 "  let step = 0; const t0 = performance.now(); let prev = t0;\n"
 "  function tick(now) {\n"
 "    if (step > 0) panDts.push(now - prev);\n"
 "    prev = now;\n"
 "    if (step >= 90 || (step >= 8 && now - t0 >= 2000)) { app.panStart = null; res(); return; }\n"
 "    const a = (step / 90) * Math.PI * 4;\n"
 "    cv.dispatchEvent(new PointerEvent('pointermove', { clientX: 700 + Math.cos(a) * 200, clientY: 450 + Math.sin(a) * 150, bubbles: true }));\n"
 "    step++; requestAnimationFrame(tick);\n"
 "  }\n"
 "  requestAnimationFrame(tick);\n"
 "});\n"
 "app.transform = { ...saved }; setTransform(); await window.__waitPaint();\n"
 "await new Promise(res => {\n"
 "  let step = 0; const t0 = performance.now(); let prev = t0;\n"
 "  function tick(now) {\n"
 "    if (step > 0) zoomDts.push(now - prev);\n"
 "    prev = now;\n"
 "    if (step >= 90 || (step >= 8 && now - t0 >= 2000)) { res(); return; }\n"
 "    const dy = (step % 16) < 8 ? -40 : 40;\n"
 "    cv.dispatchEvent(new WheelEvent('wheel', { deltaY: dy, clientX: 700, clientY: 450, bubbles: true, cancelable: true }));\n"
 "    step++; requestAnimationFrame(tick);\n"
 "  }\n"
 "  requestAnimationFrame(tick);\n"
 "});\n"
 "app.transform = saved; setTransform(); await window.__waitPaint();\n"
 "return { pan: window.__frameStats(panDts), zoom: window.__frameStats(zoomDts) };";

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        if (argc < 5) {
            fprintf(stderr, "usage: %s <repo_dir> <export_frontend_dir> <elk_bundle_path> <out_json_path>\n", argv[0]);
            return 1;
        }
        gRepoDir = [NSString stringWithUTF8String:argv[1]];
        gExportDir = [NSString stringWithUTF8String:argv[2]];
        gElkBundlePath = [NSString stringWithUTF8String:argv[3]];
        NSString *outJsonPath = [NSString stringWithUTF8String:argv[4]];

        NSString *indexFile = [gExportDir stringByAppendingPathComponent:@"project.analysis.json"];
        if (![[NSFileManager defaultManager] fileExistsAtPath:indexFile] ||
            ![[NSFileManager defaultManager] fileExistsAtPath:gElkBundlePath]) {
            printf("[skip] WebKit benchmark skipped (missing project.analysis.json or elk.bundled.js).\n");
            return 0;
        }

        NSString *htmlPath = [gRepoDir stringByAppendingPathComponent:@"graph-ui/analysis.html"];
        NSString *htmlStr = [NSString stringWithContentsOfFile:htmlPath encoding:NSUTF8StringEncoding error:nil];
        if (!htmlStr) {
            printf("[skip] WebKit benchmark skipped (graph-ui/analysis.html not found).\n");
            return 0;
        }
        htmlStr = [htmlStr stringByReplacingOccurrencesOfString:@"https://cdn.jsdelivr.net/npm/elkjs@0.9.3/lib/elk.bundled.js"
                                                     withString:@"./elk.bundled.js"];
        NSMutableArray *cleanLines = [NSMutableArray array];
        for (NSString *ln in [htmlStr componentsSeparatedByCharactersInSet:[NSCharacterSet newlineCharacterSet]]) {
            if (![ln containsString:@"fonts.googleapis.com"] && ![ln containsString:@"fonts.gstatic.com"]) {
                [cleanLines addObject:ln];
            }
        }
        gOfflineHtmlData = [[cleanLines componentsJoinedByString:@"\n"] dataUsingEncoding:NSUTF8StringEncoding];

        if (!start_http_server()) {
            printf("[skip] WebKit benchmark skipped (local loopback socket unavailable in sandbox).\n");
            return 0;
        }

        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [app finishLaunching];

        WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];
        cfg.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];

        NSWindow *win = [[NSWindow alloc] initWithContentRect:NSMakeRect(40, 40, 1440, 900)
                                                    styleMask:NSWindowStyleMaskBorderless
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        [win setReleasedWhenClosed:NO];
        [win setLevel:NSFloatingWindowLevel];
        [win setAlphaValue:0.04];
        [win setIgnoresMouseEvents:YES];
        WKWebView *wv = [[WKWebView alloc] initWithFrame:NSMakeRect(0, 0, 1440, 900) configuration:cfg];
        [win setContentView:wv];
        [win orderFrontRegardless];
        [win display];

        NSString *uiUrl = [NSString stringWithFormat:@"http://127.0.0.1:%u/ui/analysis.html", gServerPort];
        [wv loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:uiUrl]]];

        bool ready = false;
        for (int i = 0; i < 60; i++) {
            id ok = eval_js(wv, @"return (typeof ELK !== 'undefined' && typeof navigateTo === 'function');", @{}, 1.5);
            if ([ok isKindOfClass:[NSNumber class]] && [ok boolValue]) {
                ready = true;
                break;
            }
        }
        pid_t webPid = [wv respondsToSelector:@selector(_webProcessIdentifier)] ? [wv _webProcessIdentifier] : -1;
        if (!ready || webPid <= 0) {
            printf("[skip] macOS WindowServer/WebKit XPC session unavailable in current shell/sandbox; headless layout covered by bench_visualization.js.\n");
            return 0;
        }
        pid_t gpuPid = [wv respondsToSelector:@selector(_gpuProcessIdentifier)] ? [wv _gpuProcessIdentifier] : -1;
        if (gpuPid <= 0) gpuPid = find_webkit_gpu_pid(webPid);

        pthread_t gpuTid;
        pthread_create(&gpuTid, NULL, gpu_sampler_thread, NULL);
        pthread_detach(gpuTid);

        eval_js(wv, kHooksJS, @{}, 5.0);

        printf("\n================================================================================\n");
        printf("IMUS Live macOS WebKit + Mach Per-Core CPU + IOKit GPU Benchmark (1440x900)\n");
        printf("================================================================================\n");

        NSDictionary *memBefore = sample_proc_mem(webPid, gpuPid);
        NSString *projUrl = [NSString stringWithFormat:@"http://127.0.0.1:%u/export/project.analysis.json", gServerPort];
        NSDictionary *boot = eval_js(wv, kLoadIndexJS, @{@"url": projUrl}, 60.0);
        if (gpuPid <= 0) gpuPid = find_webkit_gpu_pid(webPid);

        NSArray *availViews = [boot[@"available_repo_views"] isKindOfClass:[NSArray class]]
            ? boot[@"available_repo_views"]
            : @[@"REPO_MODULES"];

        NSMutableDictionary *viewResults = [NSMutableDictionary dictionary];
        for (NSString *vk in availViews) {
            start_telemetry();
            NSDictionary *ren = eval_js(wv, kRenderViewJS, @{
                @"level": @"REPOSITORY",
                @"scopeId": [NSNull null],
                @"graphKind": vk
            }, 120.0);
            NSDictionary *renTelem = stop_telemetry();

            start_telemetry();
            NSDictionary *pz = eval_js(wv, kPanZoomJS, @{}, 60.0);
            NSDictionary *pzTelem = stop_telemetry();
            NSDictionary *memAfter = sample_proc_mem(webPid, gpuPid);

            NSDictionary *dom = ren[@"dom"];
            NSDictionary *pan = pz[@"pan"];
            NSDictionary *zoom = pz[@"zoom"];
            printf("  %-15s %5sn / %5se | SVG=%6s | ELK=%7sms DOM=%5sms Paint=%4sms Total=%7sms | Pan=%5s FPS Zoom=%5s FPS | WebFoot=%6s MiB GPU_Peak=%s%%\n",
                   [vk UTF8String],
                   [[dom[@"nodes"] description] UTF8String] ?: "?",
                   [[dom[@"edges"] description] UTF8String] ?: "?",
                   [[dom[@"svg_elements"] description] UTF8String] ?: "?",
                   [[ren[@"elk_layout_ms"] description] UTF8String] ?: "?",
                   [[ren[@"svg_dom_ms"] description] UTF8String] ?: "?",
                   [[ren[@"paint_commit_ms"] description] UTF8String] ?: "?",
                   [[ren[@"total_render_ms"] description] UTF8String] ?: "?",
                   [[pan[@"fps"] description] UTF8String] ?: "?",
                   [[zoom[@"fps"] description] UTF8String] ?: "?",
                   [[memAfter[@"web_footprint_mb"] description] UTF8String] ?: "?",
                   [[pzTelem[@"gpu_device_peak_pct"] description] UTF8String] ?: "?");

            viewResults[vk] = @{
                @"render": ren,
                @"render_telemetry": renTelem,
                @"interaction": pz,
                @"interaction_telemetry": pzTelem,
                @"memory": memAfter
            };
        }

        NSDictionary *finalReport = @{
            @"viewport": @"1440x900",
            @"export_dir": gExportDir,
            @"memory_before_load": memBefore,
            @"initial_boot": boot,
            @"repository_views": viewResults
        };
        NSData *outData = [NSJSONSerialization dataWithJSONObject:finalReport
                                                          options:NSJSONWritingPrettyPrinted
                                                            error:nil];
        [outData writeToFile:outJsonPath atomically:YES];
        printf("\nSaved macOS WebKit browser & GPU telemetry JSON -> %s\n", [outJsonPath UTF8String]);
    }
    return 0;
}
