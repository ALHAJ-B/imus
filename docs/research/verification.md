# Research Brief: Verification, Validation & Evaluation

---

## 1. The Verification Challenge

In machine learning research, evaluation is often reduced to computing aggregate accuracy on a held-out test split. In automated bug detection, **standard evaluation metrics are profoundly deceptive**:

1. **The Class Imbalance Illusion:** When 99.9% of code is non-buggy, a naive model predicting "clean" everywhere achieves 99.9% accuracy and a 0.999 ROC-AUC while providing zero utility.
2. **The "Alarm Fatigue" Threshold:** Empirical software engineering studies (Johnson et al., *Why Don't Software Developers Use Static Analysis Tools?*) demonstrate that **if more than 15% to 20% of warnings emitted by a tool are false positives, developers universally abandon the tool**.
3. **The Ground Truth Asymmetry:** In benchmark test sets, "clean" code is rarely verified clean—it merely contains no *known* reported bugs. If a model detects a genuine, previously undiscovered defect in the test set, standard evaluation frameworks penalize the model as a "false positive."

---

## 2. Rigorous Evaluation Metrics

```
┌────────────────────────────────────────────────────────────────────────┐
│                        EVALUATION METRIC CRITIQUE                      │
│                                                                        │
│   Metric         Formula                   Utility in Bug Detection    │
│   ────────────── ───────────────────────── ──────────────────────────  │
│   Accuracy       (TP + TN) / Total         USELESS (Masked by TN)      │
│   ROC-AUC        TPR vs FPR across cuts    MISLEADING (Inflated by TN) │
│   PR-AUC         Precision vs Recall curve CRITICAL (Evaluates skew)   │
│   FPR @ Recall   FPR where Recall = 80%    ESSENTIAL (Real-world proxy)│
│   Top-K Recall   Defect in top K warnings  PRACTICAL (Review triage)   │
└────────────────────────────────────────────────────────────────────────┘
```

### 2.1 Why Precision-Recall Curves Dominate ROC Curves
The False Positive Rate (FPR) is defined as:
$$\text{FPR} = \frac{\text{FP}}{\text{FP} + \text{TN}}$$
Because True Negatives ($\text{TN}$) are massive in software datasets (millions of clean lines), the denominator balloons, keeping FPR deceptively near zero even when absolute False Positives ($\text{FP}$) vastly outnumber True Positives ($\text{TP}$).

In contrast, **Precision** directly compares true discoveries against false alarms:
$$\text{Precision} = \frac{\text{TP}}{\text{TP} + \text{FP}}$$
We mandate reporting **Precision-Recall AUC (PR-AUC)** and **Precision at fixed Recall thresholds** ($P @ R=50\%$, $P @ R=80\%$).

### 2.2 Ranking & Localization Metrics
Bug detection is fundamentally a ranking and triage problem:
- **Top-$K$ Accuracy:** Does the actual defect-bearing function appear within the top $K$ ranked warnings for a repository?
- **Mean Reciprocal Rank (MRR):**
  $$\text{MRR} = \frac{1}{|Q|} \sum_{i=1}^{|Q|} \frac{1}{\text{rank}_i}$$
  Measures how high developers must look in the warning list to encounter the first true positive.

---

## 3. Ground Truth Verification & False Positive Suppression

```
┌────────────────────────────────────────────────────────────────────────┐
│                    NEUROSYMBOLIC VERIFICATION LOOP                     │
│                                                                        │
│                    ┌─────────────────────────┐                         │
│                    │  Candidate Defect Path  │                         │
│                    │   Predicted by ML / GNN │                         │
│                    └────────────┬────────────┘                         │
│                                 │ Path constraints & pointers          │
│                                 ▼                                      │
│                    ┌─────────────────────────┐                         │
│                    │  Path SMT Formulation   │                         │
│                    │   Encode branch guards  │                         │
│                    └────────────┬────────────┘                         │
│                                 │                                      │
│                                 ▼                                      │
│                    ┌─────────────────────────┐                         │
│                    │  Z3 SMT Solver Engine   │                         │
│                    └──────┬───────────┬──────┘                         │
│                           │           │                                │
│                UNSAT      │           │ SAT (Feasible Path)            │
│       ┌───────────────────┘           └──────────────────┐             │
│       ▼                                                  ▼             │
│ ┌───────────────┐                              ┌──────────────────┐    │
│ │ REJECT AS     │                              │ Targeted Fuzzing │    │
│ │ FALSE POSITIVE│                              │ / Concolic Check │    │
│ └───────────────┘                              └─────────┬────────┘    │
│                                                          │             │
│                                               Confirmed  │             │
│                                                          ▼             │
│                                                [CONFIRMED] DEFECT      │
└────────────────────────────────────────────────────────────────────────┘
```

To break through the alarm fatigue barrier, the architecture introduces a **formal verification filter**:

1. **Path Constraint Encoding:** When the ML model predicts a defect along an execution path $\pi = (e_1, e_2, \dots, e_k)$, the static engine extracts the branch conditions $C_1, C_2, \dots, C_k$ along that path.
2. **SMT Feasibility Check (Z3):** The conjunction of path conditions is submitted to the Z3 SMT solver:
   $$\Phi = C_1 \land C_2 \land \dots \land C_k \land \text{BugCondition}$$
   - **If UNSAT:** The path is mathematically impossible under program semantics. The prediction is **silently suppressed as a false positive**, preventing developer alarm fatigue.
   - **If SAT:** The solver produces a concrete satisfying assignment (a counter-example input) that triggers the path.
3. **Targeted Fuzzing & Dynamic Confirmation:** Use the SMT counter-example to initialize a directed fuzzing harness (e.g., LibFuzzer / AFL++) to execute the path concretely.
   - If the harness crashes or trips an address sanitizer: elevated to **`[CONFIRMED]`**.
   - If path is theoretically feasible but unexercised: reported as **`[SUSPECTED]`**.

---

## 4. Confidence Calibration

Deep neural networks are notoriously overconfident, frequently outputting probabilities $> 0.99$ for incorrect predictions. To make confidence scores meaningful:

```
Uncalibrated Output (Sigmoid) ──► Platt Scaling / Temperature Scaling ──► Calibrated P(Defect)
```

- **Temperature Scaling (Guo et al.):** Modulates the logit $z$ by a learned temperature parameter $T > 0$:
  $$\hat{p} = \sigma\left(\frac{z}{T}\right)$$
  Optimized on validation data via Negative Log-Likelihood without changing classification rank.
- **Expected Calibration Error (ECE):**
  $$\text{ECE} = \sum_{m=1}^{M} \frac{|B_m|}{N} \left| \text{acc}(B_m) - \text{conf}(B_m) \right|$$
  Measures whether an 80% confidence prediction is genuinely accurate 80% of the time.

---

## 5. Rigorous Evaluation Protocol

Every model iteration in `experiments/` must comply with three non-negotiable evaluation protocols:

### Protocol 1: Project-Disjoint Partitioning
- Models evaluated on a repository $R_{\text{test}}$ must never have observed code, commits, or developers from $R_{\text{test}}$ during pre-training, fine-tuning, or validation.

### Protocol 2: Statistical Significance Testing
- Do not report single-point accuracy improvements.
- Use **McNemar's Test** for paired binary classifications:
  $$\chi^2 = \frac{(|b - c| - 1)^2}{b + c}$$
  to verify whether a model's superior detection count over a baseline is statistically significant ($p < 0.01$) rather than random noise.
- Compute $95\%$ bootstrap confidence intervals across 1,000 resamples for all PR-AUC curves.

### Protocol 3: The "Trivial Baseline" Falsification Check
Before claiming that a GNN or Transformer has learned semantic bug mechanisms, the model must be tested against:
1. **The Frequency Baseline:** Classifying bugs purely by line length, cyclomatic complexity, or token count.
2. **The Name-Permutation Check:** Randomizing all identifier names. If the model's accuracy drops to zero on memory safety bugs, it was merely memorizing function names rather than learning pointer graph semantics.

---

## 6. Open Questions in Verification

- *How do we efficiently verify concurrency race predictions where SMT solvers face thread-scheduling explosion?*
- *Can we synthesize minimal reproducing unit tests automatically for SAT counter-examples?*
- *What is the computational overhead of running Z3 on every candidate prediction emitted by the ML layer, and how can we prune SMT invocations?*
