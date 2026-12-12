#include "../include/api.h"

static int helper(int x) {
    return x + 100;
}

int run_pipeline(int seed, int (*custom_hook)(int)) {
    WorkUnit first = compute_work(helper(seed));
    WorkUnit second = first;

    if (first > 0) {
        second = compute_work(first);
    }

    int hooked = custom_hook(second);
    external_audit_log(hooked);
    return hooked;
}
