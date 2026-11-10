# Research Brief: Model Architectures — GNNs, Transformers & Hybrids

---

## 1. Overview & Architectural Landscape

The machine learning architecture for AI Code Reviewer must solve a dual-nature problem:
1. **The Semantic & Topological Nature:** Code is a rigorous graph of control paths, data dependencies, and memory lifetimes.
2. **The Lexical & Pragmatic Nature:** Code is written by humans using natural language identifiers, explanatory docstrings, architectural metaphors, and idiomatic conventions.

An optimal model architecture cannot treat code merely as a sequence of text tokens, nor can it discard the rich semantic signal embedded in variable names and comments.

---

## 2. Sequence-Based Code Transformers

```
┌────────────────────────────────────────────────────────────────────────┐
│                        SEQUENCE TRANSFORMER ARCHITECTURE               │
│                                                                        │
│   Input: [CLS] void *p = malloc(n); free(p); return p->val; [SEP]     │
│             │          │           │         │         │               │
│             ▼          ▼           ▼         ▼         ▼               │
│   ┌──────────────────────────────────────────────────────────────┐     │
│   │   Pretrained Transformer Encoder (CodeBERT / StarCoder)       │     │
│   │   Self-Attention across all pairwise tokens (Context Window) │     │
│   └──────────────────────────────┬───────────────────────────────┘     │
│                                  ▼                                     │
│                     [CLS] Representation Vector                        │
│                                  ▼                                     │
│                     Linear Classification Head ──► P(Buggy)            │
└────────────────────────────────────────────────────────────────────────┘
```

### 2.1 State of the Art
- **Pretrained Foundation Models:** CodeBERT, GraphCodeBERT (Guo et al.), UniXcoder, CodeT5+ (Wang et al.), StarCoder 2, Code Llama.
- **Mechanism:** Multi-layer bidirectional self-attention trained on hundreds of billions of code tokens via Masked Language Modeling (MLM), Next Token Prediction, and Bimodal contrastive objectives (Code-Text alignment).

### 2.2 Strengths for Bug Detection
- **Lexical Intuition:** Immediately identifies suspicious naming mismatches (e.g., a function named `is_authenticated()` that returns `true` on error).
- **Massive Pretrained Knowledge:** Encapsulates common standard library idioms, framework usage, and security vulnerabilities observed in public repositories.
- **Handling Syntactic Incompleteness:** Operates effectively on code fragments, uncompilable snippets, and individual diff hunks.

### 2.3 Fatal Limitations for Semantic Defects
- **Attention Dissipation:** While self-attention is theoretically all-to-all, in practice it dissipates over long sequences. Distant pointer relationships (e.g., allocating a struct at line 20 and dereferencing it after free at line 850) are frequently missed.
- **Quadratic Complexity:** Standard self-attention scales as $O(L^2)$ with token length $L$, severely restricting interprocedural analysis across entire files.
- **Lack of Program Invariant Guarantees:** A transformer has no intrinsic concept of variable lifetimes, basic block dominators, or reachability lattices.

---

## 3. Graph Neural Networks (GNNs) on Program Graphs

```
┌────────────────────────────────────────────────────────────────────────┐
│                         GRAPH NEURAL NETWORK (GNN)                     │
│                                                                        │
│   Graph Nodes (AST / Statements) ──► Node Feature Embeddings $h_v^{(0)}$│
│   Multi-Relational Edges: (AST_CHILD, CFG_NEXT, DFG_REACHES, CALLS)    │
│                                                                        │
│   Message Passing Layer $k$:                                           │
│   $m_v^{(k)} = \sum_{u \in \mathcal{N}(v)} \sum_{r \in \mathcal{R}}   │
│                W_r h_u^{(k-1)}$                                        │
│   $h_v^{(k)} = \text{GRU}\left(h_v^{(k-1)}, m_v^{(k)}\right)$          │
│                                                                        │
│   Graph Readout (Pooling) ──► Subgraph Representation $h_G$            │
│                                  ▼                                     │
│                          Classification Head ──► P(Buggy)              │
└────────────────────────────────────────────────────────────────────────┘
```

### 3.1 Gated Graph Neural Networks (GGNN) & Devign
- **The Devign Model (Zhou et al., 2019):** Applied GGNNs to composite Code Property Graphs (AST + CFG + DFG + Natural Code Sequence edges).
- **Mechanism:** Nodes represent code statements initialized with token embeddings. Messages are propagated along typed edges using Gated Recurrent Units (GRU) as node state update functions.
- **Graph Attention Networks (GAT):** Computes learnable attention coefficients $\alpha_{uv}$ across neighboring graph nodes, allowing the model to prioritize data-flow edges over less informative AST hierarchy edges.

### 3.2 Strengths
- **Exact Topological Grounding:** Explicitly routes information along execution paths (CFG) and value lifecycles (DFG).
- **Scale Invariance:** Graph structure is unaffected by whitespace, indentation, or superficial token reordering.
- **Slicing Compatibility:** Can be executed directly over focused backward/forward program slices.

### 3.3 Critical Challenges
- **Over-Smoothing:** Stacking more than 4–8 GNN layers causes node embeddings to converge toward a uniform average, losing individual statement identity. This limits the "receptive field" of the graph.
- **Information Bottlenecks:** Message passing across large graphs can cause edge congestion, dropping long-distance dependency signals.

---

## 4. Graph Transformers: The Best of Both Worlds

To solve the over-smoothing of GNNs and the topological blindness of sequence transformers, **Graph Transformers** (e.g., Graphormer, Ying et al.) have emerged as a premier research target:

1. **Global Self-Attention with Graph Biases:** Every node can attend to every other node in the graph, preventing over-smoothing.
2. **Shortest-Path Distance (SPD) Bias:** Add a learnable spatial bias $b_{\phi(u, v)}$ to the attention matrix based on the shortest graph distance between node $u$ and node $v$ in the CPG:
   $$A_{uv} = \frac{(h_u W_Q)(h_v W_K)^T}{\sqrt{d}} + b_{\phi(u, v)} + c_{\text{edge}(u, v)}$$
3. **Structural Positional Encodings:** Compute eigenvectors of the Graph Laplacian ($\Delta = D - A$) to provide absolute coordinate embeddings for graph topology, analogous to sinusoidal embeddings in text.

---

## 5. Hybrid Multi-View Architectures

```
┌────────────────────────────────────────────────────────────────────────┐
│                     HYBRID DUAL-TOWER ARCHITECTURE                     │
│                                                                        │
│      Source Code Tokens                   Code Property Graph          │
│              │                                     │                   │
│              ▼                                     ▼                   │
│   ┌──────────────────────┐              ┌──────────────────────┐       │
│   │  Sequence Transformer│              │     Graph Neural     │       │
│   │    (Text & Idioms)   │              │   Network (Topology) │       │
│   └──────────┬───────────┘              └──────────┬───────────┘       │
│              │ Context Embeddings                  │ Structural Vectors│
│              └──────────────────┬──────────────────┘                   │
│                                 │                                      │
│                                 ▼                                      │
│                  ┌──────────────────────────────┐                      │
│                  │  Cross-Attention Fusion Layer│                      │
│                  └──────────────┬───────────────┘                      │
│                                 ▼                                      │
│               Joint Latent Representation $Z_{\text{code}}$            │
│                                 │                                      │
│                 ┌───────────────┴───────────────┐                      │
│                 ▼                               ▼                      │
│        Defect Classification        Statement Localization             │
│        (Is this slice buggy?)       (Which exact node caused it?)      │
└────────────────────────────────────────────────────────────────────────┘
```

The dual-tower design decouples the learning of human syntactic intent from the formal execution graph:
- **Tower A (Lexical):** Encodes identifiers, method names, comments, and framework APIs using a pretrained code transformer.
- **Tower B (Structural):** Encodes statement-level dependencies using a message-passing GNN over the Code Property Graph.
- **Fusion Layer:** Projects both embeddings into a shared manifold, allowing the model to identify discrepancies between *stated intent* (Tower A) and *concrete implementation* (Tower B).

---

## 6. Interpretability & Explainability

Developer trust hinges on explainability. A raw probability score ($P = 0.94$) is useless in a code review. The model must explain *why*.

- **GNNExplainer & Subgraph Attribution:** Identifies the minimal compact subgraph of nodes (statements) and edges (data-flow paths) that maximizes the mutual information with the defect prediction.
- **Attention Heatmaps on Slices:** Visualizes which variables and branch conditions dominated the cross-attention weights.
- **Counterfactual Generation:** Generates the minimal edit required to flip the prediction from *buggy* to *clean*, directly proposing a candidate fix to the developer.

---

## 7. Comparative Assessment Matrix

| Dimension | Token Transformer | Pure GNN (GGNN / GAT) | Graph Transformer | Hybrid Dual-Tower |
| :--- | :--- | :--- | :--- | :--- |
| **Local Logic Bugs** | Excellent | Moderate | Good | Excellent |
| **Data Flow / Taint** | Poor | Very Good | Excellent | Excellent |
| **Memory Lifetimes (UAF)** | Very Poor | Good | Very Good | Excellent |
| **Interprocedural Scale** | Poor ($O(L^2)$) | Moderate (Memory) | High (with sparse attention) | High |
| **Robustness to Renaming** | Low (overfits names) | Absolute (graph invariant) | High | High |
| **Training Compute Cost** | Very High | Moderate | High | High |
| **Project Priority** | *Baseline* | *Component Exploration* | *Phase 5 Exploration* | **[Target Architecture]** |
