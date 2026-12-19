"use client";

import type { ELK as ElkInstance, ElkEdgeSection, ElkNode } from "elkjs/lib/elk-api.js";
import { useCallback, useEffect, useRef, useState } from "react";
import type { GraphEdge, GraphNode, GraphPayload } from "@/types/imus";

export type GraphMode = "overview" | "cfg" | "dfg" | "pdg";

interface PositionedNode {
  data: GraphNode;
  x: number;
  y: number;
  width: number;
  height: number;
}

interface PositionedEdge {
  id: string;
  data: GraphEdge;
  sections: ElkEdgeSection[];
}

interface PositionedGraph {
  width: number;
  height: number;
  nodes: PositionedNode[];
  edges: PositionedEdge[];
}

interface Transform {
  scale: number;
  x: number;
  y: number;
}

const VIEWBOX_WIDTH = 1000;
const VIEWBOX_HEIGHT = 640;

const MODE_LABELS: Record<GraphMode, string> = {
  overview: "Project overview",
  cfg: "Control-flow graph",
  dfg: "Data-flow graph",
  pdg: "Program-dependence graph",
};

function nodeHeight(node: GraphNode) {
  return node.path ? 86 : 72;
}

function edgeClass(edge: GraphEdge) {
  const relation = edge.relation.toLowerCase();
  if (relation.includes("memory")) return "memory";
  if (relation.includes("control") || relation.includes("cfg")) return "control";
  if (relation.includes("data") || relation.includes("def") || relation.includes("use")) return "data";
  if (relation.includes("depend")) return "dependence";
  return "structural";
}

function GraphUnavailable({ mode }: { mode: GraphMode }) {
  return (
    <div className="graph-placeholder">
      <div className="graph-placeholder-icon" aria-hidden="true">⌘</div>
      <h2>{MODE_LABELS[mode]}</h2>
      <p>
        This graph type is available in the interface, but its data source
        hasn&apos;t been connected yet.
      </p>
    </div>
  );
}

export function AnalysisGraph({
  graph,
  mode,
  onSelectNode,
}: {
  graph: GraphPayload;
  mode: GraphMode;
  onSelectNode: (node: GraphNode | null) => void;
}) {
  const svgRef = useRef<SVGSVGElement>(null);
  const dragRef = useRef<{ pointerId: number; x: number; y: number } | null>(null);
  const [layout, setLayout] = useState<PositionedGraph | null>(null);
  const [layoutError, setLayoutError] = useState<string | null>(null);
  const [selectedNodeId, setSelectedNodeId] = useState<string | null>(null);
  const [transform, setTransform] = useState<Transform>({ scale: 1, x: 0, y: 0 });

  useEffect(() => {
    let active = true;
    setLayout(null);
    setLayoutError(null);
    setSelectedNodeId(null);
    onSelectNode(null);

    if (mode !== "overview" || graph.nodes.length === 0) return () => { active = false; };

    const nodeIds = new Set(graph.nodes.map((node) => node.id));
    if (nodeIds.size !== graph.nodes.length) {
      setLayoutError("The graph contains duplicate node IDs and cannot be laid out.");
      return () => { active = false; };
    }

    const edgeMap = new Map<string, GraphEdge>();
    const elkEdges = graph.edges.flatMap((edge, index) => {
      if (!nodeIds.has(edge.source) || !nodeIds.has(edge.target)) return [];
      const id = `edge-${index}`;
      edgeMap.set(id, edge);
      return [{ id, sources: [edge.source], targets: [edge.target] }];
    });

    const graphInput: ElkNode = {
      id: "project-overview",
      layoutOptions: {
        "elk.algorithm": "layered",
        "elk.direction": "DOWN",
        "elk.edgeRouting": "ORTHOGONAL",
        "elk.spacing.nodeNode": "32",
        "elk.layered.spacing.nodeNodeBetweenLayers": "56",
      },
      children: graph.nodes.map((node) => ({
        id: node.id,
        width: 238,
        height: nodeHeight(node),
      })),
      edges: elkEdges,
    };

    let elk: ElkInstance | null = null;
    async function calculateLayout() {
      try {
        const { default: ElkConstructor } = await import("elkjs/lib/elk.bundled.js");
        if (!active) return;
        elk = new ElkConstructor();
        const result = await elk.layout(graphInput);
        if (!active) return;
        const nodeData = new Map(graph.nodes.map((node) => [node.id, node]));
        const positionedNodes = (result.children || []).flatMap((node) => {
          const data = nodeData.get(node.id);
          if (!data || node.x === undefined || node.y === undefined) return [];
          return [{
            data,
            x: node.x,
            y: node.y,
            width: node.width || 238,
            height: node.height || nodeHeight(data),
          }];
        });
        const positionedEdges = (result.edges || []).flatMap((edge) => {
          const data = edgeMap.get(edge.id);
          if (!data || !edge.sections?.length) return [];
          return [{ id: edge.id, data, sections: edge.sections }];
        });
        const nextLayout = {
          width: result.width || 1,
          height: result.height || 1,
          nodes: positionedNodes,
          edges: positionedEdges,
        };
        setLayout(nextLayout);

        const scale = Math.max(.12, Math.min(
          1.2,
          (VIEWBOX_WIDTH - 72) / nextLayout.width,
          (VIEWBOX_HEIGHT - 72) / nextLayout.height,
        ));
        setTransform({
          scale,
          x: (VIEWBOX_WIDTH - nextLayout.width * scale) / 2,
          y: (VIEWBOX_HEIGHT - nextLayout.height * scale) / 2,
        });
      } catch (error: unknown) {
        if (active) {
          setLayoutError(error instanceof Error ? error.message : "Could not lay out this graph.");
        }
      } finally {
        elk?.terminateWorker();
      }
    }

    void calculateLayout();

    return () => {
      active = false;
      elk?.terminateWorker();
    };
  }, [graph, mode, onSelectNode]);

  const fitGraph = useCallback(() => {
    if (!layout) return;
    const scale = Math.max(.12, Math.min(
      1.2,
      (VIEWBOX_WIDTH - 72) / layout.width,
      (VIEWBOX_HEIGHT - 72) / layout.height,
    ));
    setTransform({
      scale,
      x: (VIEWBOX_WIDTH - layout.width * scale) / 2,
      y: (VIEWBOX_HEIGHT - layout.height * scale) / 2,
    });
  }, [layout]);

  const zoomAt = useCallback((factor: number, x: number, y: number) => {
    setTransform((current) => {
      const scale = Math.min(4, Math.max(.12, current.scale * factor));
      const graphX = (x - current.x) / current.scale;
      const graphY = (y - current.y) / current.scale;
      return { scale, x: x - graphX * scale, y: y - graphY * scale };
    });
  }, []);

  function handleWheel(event: React.WheelEvent<SVGSVGElement>) {
    event.preventDefault();
    const bounds = event.currentTarget.getBoundingClientRect();
    zoomAt(
      event.deltaY < 0 ? 1.1 : 1 / 1.1,
      ((event.clientX - bounds.left) / bounds.width) * VIEWBOX_WIDTH,
      ((event.clientY - bounds.top) / bounds.height) * VIEWBOX_HEIGHT,
    );
  }

  function handlePointerDown(event: React.PointerEvent<SVGSVGElement>) {
    if (event.button !== 0 || (event.target as Element).closest(".analysis-node, .analysis-edge")) return;
    dragRef.current = { pointerId: event.pointerId, x: event.clientX, y: event.clientY };
    event.currentTarget.setPointerCapture(event.pointerId);
  }

  function handlePointerMove(event: React.PointerEvent<SVGSVGElement>) {
    if (!dragRef.current || dragRef.current.pointerId !== event.pointerId) return;
    const bounds = event.currentTarget.getBoundingClientRect();
    const deltaX = (event.clientX - dragRef.current.x) * VIEWBOX_WIDTH / bounds.width;
    const deltaY = (event.clientY - dragRef.current.y) * VIEWBOX_HEIGHT / bounds.height;
    dragRef.current.x = event.clientX;
    dragRef.current.y = event.clientY;
    setTransform((current) => ({ ...current, x: current.x + deltaX, y: current.y + deltaY }));
  }

  function handlePointerUp() {
    dragRef.current = null;
  }

  function selectNode(node: GraphNode) {
    setSelectedNodeId(node.id);
    onSelectNode(node);
  }

  if (mode !== "overview") return <GraphUnavailable mode={mode} />;
  if (layoutError) {
    return <div className="graph-placeholder graph-error" role="alert">{layoutError}</div>;
  }
  if (!graph.nodes.length) {
    return <div className="graph-placeholder">No project nodes were returned for this analysis.</div>;
  }

  return (
    <div className="analysis-graph">
      <div className="analysis-graph-tools">
        <span className="graph-prompt">Drag to pan · Scroll to zoom · Select a node for details</span>
        <div className="graph-zoom-controls" role="group" aria-label="Graph zoom">
          <button type="button" onClick={() => zoomAt(1 / 1.2, VIEWBOX_WIDTH / 2, VIEWBOX_HEIGHT / 2)} aria-label="Zoom out">−</button>
          <button type="button" onClick={fitGraph}>Fit</button>
          <button type="button" onClick={() => zoomAt(1.2, VIEWBOX_WIDTH / 2, VIEWBOX_HEIGHT / 2)} aria-label="Zoom in">+</button>
        </div>
      </div>
      <div className="analysis-graph-viewport">
        {!layout && !layoutError && <div className="loading-state graph-loading">Laying out project graph…</div>}
        {layout && (
          <svg
            ref={svgRef}
            className="analysis-graph-svg"
            viewBox={`0 0 ${VIEWBOX_WIDTH} ${VIEWBOX_HEIGHT}`}
            role="img"
            aria-label="Project file and module relationships"
            onWheel={handleWheel}
            onPointerDown={handlePointerDown}
            onPointerMove={handlePointerMove}
            onPointerUp={handlePointerUp}
            onPointerCancel={handlePointerUp}
            onClick={(event) => {
              if (event.target === event.currentTarget) {
                setSelectedNodeId(null);
                onSelectNode(null);
              }
            }}
          >
            <defs>
              <marker id="project-arrowhead" viewBox="0 0 10 10" refX="8" refY="5" markerWidth="7" markerHeight="7" orient="auto">
                <path d="M 0 0 L 10 5 L 0 10 z" fill="#718078" />
              </marker>
            </defs>
            <g transform={`translate(${transform.x} ${transform.y}) scale(${transform.scale})`}>
              {layout.edges.map((edge) => (
                <g key={edge.id}>
                  {edge.sections.map((section) => {
                    const points = [section.startPoint, ...(section.bendPoints || []), section.endPoint];
                    const path = points.map((point, index) =>
                      `${index === 0 ? "M" : "L"} ${point.x} ${point.y}`,
                    ).join(" ");
                    return (
                      <path
                        key={section.id}
                        className={`analysis-edge ${edgeClass(edge.data)} ${edge.data.certainty === "UNKNOWN" ? "uncertain" : ""}`}
                        d={path}
                        markerEnd="url(#project-arrowhead)"
                      />
                    );
                  })}
                </g>
              ))}
              {layout.nodes.map((node) => (
                <g
                  key={node.data.id}
                  className={`analysis-node ${node.data.kind} ${node.data.status.toLowerCase()} ${selectedNodeId === node.data.id ? "selected" : ""}`}
                  transform={`translate(${node.x} ${node.y})`}
                  role="button"
                  tabIndex={0}
                  aria-label={`${node.data.kind}: ${node.data.label}`}
                  onClick={(event) => {
                    event.stopPropagation();
                    selectNode(node.data);
                  }}
                  onKeyDown={(event) => {
                    if (event.key === "Enter" || event.key === " ") {
                      event.preventDefault();
                      selectNode(node.data);
                    }
                  }}
                >
                  <rect className="analysis-node-card" width={node.width} height={node.height} rx="8" />
                  <text className="analysis-node-kind" x="14" y="21">{node.data.kind.toUpperCase()}</text>
                  <text className="analysis-node-status" x={node.width - 14} y="21" textAnchor="end">
                    {node.data.status}
                  </text>
                  <text className="analysis-node-label" x="14" y="46">
                    {node.data.label.length > 30 ? `${node.data.label.slice(0, 27)}…` : node.data.label}
                  </text>
                  {node.data.path && (
                    <text className="analysis-node-path" x="14" y="66">
                      {node.data.path.length > 34 ? `${node.data.path.slice(0, 31)}…` : node.data.path}
                    </text>
                  )}
                </g>
              ))}
            </g>
          </svg>
        )}
      </div>
      <div className="analysis-graph-footer">
        <span>{graph.nodes.length} nodes</span>
        <span>{graph.edges.length} relationships</span>
        {graph.edges.length === 0 && <span>No file relationships returned for this analysis.</span>}
      </div>
    </div>
  );
}
