# Imus — Design Philosophy & Engineering Principles

## 1. Purpose

Imus exists to help developers understand software beyond its visible abstractions.

Its purpose is not simply to identify bugs, enumerate symbols, or produce large volumes of analysis. It aims to uncover the underlying structures, relationships, dependencies, constraints, and mechanisms that make a software system work.

Imus should act as an observer and analytical companion to the developer, not as a replacement for their understanding or judgment.

## 2. On-Demand Analysis

Analysis should be performed when it is needed, not simply because it is available.

- Avoid performing expensive analysis without a reason.
- Avoid constructing representations that the requested operation does not require.
- Allow users to request progressively deeper analysis.
- Reuse existing results when doing so is valid and safe.
- Do not force users to consume information they did not request.

The goal is to provide the necessary capabilities without imposing unnecessary computational or cognitive costs.

## 3. Composable Architecture

Imus should be built around a shared foundation with independent, composable capabilities.

- Core infrastructure should provide common representations and services.
- Analysis subsystems should have clearly defined responsibilities.
- Independent capabilities should not duplicate fundamental infrastructure.
- One subsystem should not require unrelated subsystems without a genuine dependency.
- New capabilities should be possible without unnecessarily complicating existing ones.

The architecture should support growth without making every capability mandatory.

## 4. Evidence Before Conclusions

Imus must distinguish between what it knows, what it has established, and what it cannot determine.

- `UNKNOWN` is not `NONE`.
- An unresolved relationship is not proof that a relationship does not exist.
- Partial extraction must not be presented as complete extraction.
- Conclusions should retain traceable supporting information.
- Uncertainty should be represented rather than hidden.

Imus should never manufacture certainty to produce a more convincing answer.

## 5. Progressive Understanding

Software understanding should be built in layers.

A developer might initially need a simple structural answer, then request deeper information about control flow, data dependencies, memory behavior, or other relationships.

Imus should support this progression without requiring every analysis layer to be constructed in advance.

The complexity of the analysis should follow the complexity of the question.

## 6. Resource Awareness

Resources are not unlimited, and unnecessary work is still work.

Imus should consider:

- CPU consumption.
- Memory consumption.
- Storage requirements.
- Analysis time.
- Intermediate representation costs.
- The cost of maintaining and retaining analysis results.

Performance is not simply about completing an operation faster. It is also about avoiding operations that do not need to happen.

## 7. Continuous Evaluation

Imus must be tested against software beyond the codebases used during its development.

Its evaluation should include:

- Real-world repositories.
- Different architectural styles.
- Different codebase sizes.
- Unusual and unexpected language constructs.
- Incomplete or malformed source code.
- Previously unsupported scenarios.

Benchmarking should expose limitations, not merely demonstrate strengths.

Failures, incomplete results, and unexpected behavior are valuable engineering feedback.

Every meaningful discovery should have the potential to become a regression test.

## 8. Honest Capability Boundaries

Imus should not claim capabilities it does not possess.

Unsupported constructs, unresolved relationships, incomplete analyses, and resource limitations should be visible.

Extensibility should be preferred over pretending that the existing implementation can handle everything.

## 9. Guiding Principle

Imus should do what it does best, provide what is needed when requested, and avoid doing unnecessary work.

Its purpose is not to know everything about a codebase at once.

Its purpose is to help developers understand what lies beneath the abstractions, one question and one layer at a time.
