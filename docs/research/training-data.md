# Research Brief: Training Data, Mining & Dataset Engineering

---

## 1. The Core Data Challenge

In computer vision or natural language processing, data is abundant, natural, and intuitively labelable by humans. In machine learning for code review and bug detection, **training data is one of the most hazardous engineering bottlenecks in the entire discipline**.

The difficulties stem from structural characteristics of software defects:
1. **Extreme Class Imbalance:** In production-quality software, defect-bearing lines constitute far less than $0.1\%$ of total code volume. A model that blindly predicts *"clean"* achieves $99.9\%$ accuracy while remaining completely useless.
2. **Severe Label Noise:** Most publicly available vulnerability datasets rely on heuristic git commit mining, where refactorings, documentation updates, and cosmetic changes are conflated with actual bug fixes.
3. **Data Leakage & Memorization:** Because open-source software is heavily cloned, forked, and templated, standard random train/test splits lead to massive test set leakage. Models often memorize project-specific variable names or styling patterns rather than generalizing bug mechanisms.

---

## 2. Survey of Existing Benchmarks & Datasets

| Dataset | Primary Source | Size | Labeling Methodology | Critical Known Limitations |
| :--- | :--- | :--- | :--- | :--- |
| **Devign** (Zhou et al., 2019) | C code from QEMU and FFmpeg | ~27,000 functions | Manual verification of commit-mined vulnerability fixes | Restricted to only two C codebases; high internal domain bias; function-level only. |
| **Big-Vul** (Fan et al., 2020) | CVE / NVD entries across C/C++ projects | ~188,000 C/C++ functions | Scraped CVE descriptions mapped to GitHub commit hashes | Tangled commits; includes large cosmetic refactorings; significant label noise (~30% dirty labels). |
| **Juliet Test Suite** (NIST) | Synthetic C/C++ & Java code | ~64,000 test cases | Artificially generated code pairs with known CWEs (good vs bad) | **Synthetic bias:** unrealistic variable naming, trivial control flow, no real-world engineering complexity. Models achieve 99% accuracy on Juliet but fail completely on real code. |
| **D2A** (IBM, 2021) | Open-source C/C++ projects | ~1.2 million samples | Differential static analysis (Meta Infer runs pre-commit and post-commit) | Inherits all false positives and blind spots of Meta Infer; model learns to emulate Infer rather than learn novel bugs. |
| **ReVeal** (Chakraborty et al., 2021) | Chromium and Linux kernel | ~18,000 functions | Rigorously scrubbed and deduplicated security commits | Small sample size after strict cleaning; highly skewed towards low-level kernel patterns. |
| **MVD / CrossVul** | Cross-project CVE repositories | Variable | CVE commit mining with vulnerability type mapping | Vulnerability fixes often span multiple files, making single-function cuts incomplete. |

---

## 3. Data Collection Strategies

```
┌────────────────────────────────────────────────────────────────────────┐
│                        DATA COLLECTION STRATEGIES                      │
│                                                                        │
│   1. Bug-Fix Mining       2. Synthetic Mutation    3. Static Oracles   │
│   (VCS Commits)           (Fault Injection)        (Differential Runs) │
│   ┌─────────────────┐     ┌──────────────────┐     ┌─────────────────┐ │
│   │ Real-world code │     │ Infinite volume  │     │ Automated scale │ │
│   │ Realistic bugs  │     │ Clean labels     │     │ Precise line IDs│ │
│   └────────┬────────┘     └────────┬─────────┘     └────────┬────────┘ │
│            │                       │                        │          │
│   [High Noise / Tangled]  [Synthetic Bias]         [Inherits Tool Bugs]│
│            │                       │                        │          │
│            └───────────────────────┼────────────────────────┘          │
│                                    ▼                                   │
│                     ┌─────────────────────────────┐                    │
│                     │ Hybrid Sanitization Pipeline│                    │
│                     │ Deduplication & Verification│                    │
│                     └─────────────────────────────┘                    │
└────────────────────────────────────────────────────────────────────────┘
```

### 3.1 Bug-Fix Mining from Version Control
- **The SZZ Algorithm (Śliwerski, Zimmermann, Zeller, 2005):**
  1. Identifies bug-fixing commits via issue tracker IDs or keywords (`fix`, `bug`, `patch`, `CVE`).
  2. Runs `git blame` on the deleted/modified lines of the fix to identify the *bug-introducing commit* (the "V-commit").
  3. Designates the pre-fix state as buggy ($y=1$) and post-fix state as clean ($y=0$).
- **Failure Modes:**
  - *Tangled Commits:* A commit fixing a bug often includes whitespace cleanups, renaming, or unrelated feature tweaks. If a model trains on the entire commit diff, it learns to associate harmless renamings with defects.
  - *Mitigation:* Apply **diff slicing** to isolate only those lines that directly impact the modified control or data dependencies.

### 3.2 Synthetic Bug Injection (Mutation Testing)
- **Concept:** Take verified, clean production code and programmatically inject realistic bug mutations.
- **Representative Operators:**
  - *Boundary Mutation:* Change `<` to `<=`, or swap `offset` with `offset - 1`.
  - *Null Check Deletion:* Remove `if (ptr == NULL) return;` guards preceding pointer dereferences.
  - *Resource Leak Injection:* Delete `free(handle)` or `close(fd)` along error-handling early returns.
  - *Lock Omission:* Remove mutex acquisition around shared state writes.
- **Fidelity Question:** *Do synthetic mutants reflect real software faults?*  
  Just et al. (*"Are Mutants a Valid Substitute for Real Faults in Software Testing?"*, FSE 2014) established that mutant detection correlates strongly with real bug detection, provided the mutation operators are non-trivial and domain-representative.

### 3.3 Differential Static Analysis as a Pseudo-Oracle
- Run heavy static analysis (Infer, CodeQL, Clang Analyzer) on commit $C_{i}$ and commit $C_{i+1}$.
- If a warning disappears in $C_{i+1}$ without the underlying code being deleted, infer that the developer deliberately resolved a true positive.

---

## 4. Mitigating Class Imbalance & Data Leakage

### 4.1 Class Imbalance Strategies
1. **Focal Loss (Lin et al.):**
   $$\text{FL}(p_t) = -\alpha_t (1 - p_t)^\gamma \log(p_t)$$
   Down-weights easy, well-classified clean examples ($\gamma = 2$) and focuses gradient updates on hard, ambiguous defect samples.
2. **Cost-Sensitive Learning:** Heavily penalize false negatives during training to encourage model recall.
3. **Hard Negative Mining:** Sample "almost buggy" clean code (e.g., complex multi-branch functions with complex pointer arithmetic that are verified clean) rather than trivial getters/setters.

### 4.2 Data Leakage Prevention (Split Protocol)
- **Zero Random Splits:** Never split code samples randomly.
- **Project-Disjoint Splits:** Entire repositories must be placed strictly in *Train*, *Validation*, or *Test*. A model evaluated on the Linux kernel must never have seen any file or commit from the Linux kernel during training.
- **Temporal Holdout Sets:** Train only on commits before year $T$ (e.g., 2022); test on commits from year $T+1$ (e.g., 2023) to evaluate real-world forward generalization.
- **Subtree Hashing:** Compute AST subtree hashes to detect and purge copy-pasted utility functions across different projects.

---

## 5. Conceptual Data Pipeline Architecture

```
┌────────────────────────────────────────────────────────────────────────┐
│ 1. REPOSITORY HARVESTING                                               │
│    Curate 1,000+ high-quality open-source C/C++/Python/Rust repos      │
└───────────────────────────────────┬────────────────────────────────────┘
                                    │
                                    ▼
┌────────────────────────────────────────────────────────────────────────┐
│ 2. COMMIT MINING & FILTERING                                           │
│    SZZ tracking, CVE matching, discard commits > 100 LOC (anti-tangle) │
└───────────────────────────────────┬────────────────────────────────────┘
                                    │
                                    ▼
┌────────────────────────────────────────────────────────────────────────┐
│ 3. DIFF SLICING & AST EXTRACTION                                       │
│    Extract modified subgraphs via backward PDG slicing from edit sites │
└───────────────────────────────────┬────────────────────────────────────┘
                                    │
                                    ▼
┌────────────────────────────────────────────────────────────────────────┐
│ 4. DEDUPLICATION & SANITIZATION                                        │
│    Hash AST subtrees, purge duplicates, remove license boilerplate     │
└───────────────────────────────────┬────────────────────────────────────┘
                                    │
                                    ▼
┌────────────────────────────────────────────────────────────────────────┐
│ 5. SPLITTING PROTOCOL                                                  │
│    Partition into Project-Disjoint and Temporal Train/Val/Test subsets │
└────────────────────────────────────────────────────────────────────────┘
```

---

## 6. Ethical & Legal Considerations

- **Open Source Licensing:** Respect repository licenses (GPL, Apache 2.0, MIT, BSD) when harvesting code. Model checkpoints must not act as memorization engines for proprietary or restricted code.
- **Responsible Disclosure:** If our mining pipeline or experimental models uncover an unpatched zero-day vulnerability in an active open-source project, follow standard 90-day responsible disclosure protocols.
- **Credential & Secret Scrubbing:** Automatically strip hardcoded API keys, tokens, passwords, and PII from datasets prior to graph serialization.
