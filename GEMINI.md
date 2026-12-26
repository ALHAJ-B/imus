Project Operating Instructions

Purpose

This file defines how Gemini CLI should operate within this repository.

Project knowledge is maintained in ".gemini/context/".

Context loading

At the beginning of a session:

1. Read ".gemini/context/project.md".
2. Read ".gemini/context/status.md".
3. Read ".gemini/context/session.md".
4. Consult architecture.md and decisions.md only when relevant to the task.

Do not load every project document unnecessarily.

Development rules

- Verify implementation before documenting it as complete.
- Distinguish IMPLEMENTED, PARTIAL, NOT IMPLEMENTED, UNKNOWN and NONE.
- Preserve established architectural decisions.
- Do not revisit settled decisions without new evidence.
- Avoid repository-wide investigations for localized tasks.
- Avoid unnecessary abstractions and scope expansion.
- Do not modify unrelated subsystems.
- Prefer existing implementations over unnecessary rewrites.

Context maintenance

Update session.md when meaningful work is completed.

Update status.md when implementation status changes.

Update decisions.md when an architectural decision is made or changed.

Keep permanent project knowledge separate from temporary debugging information.

Working discipline

- Investigate before modifying.
- Explain intended changes briefly.
- Implement incrementally.
- Test changes.
- Report verified results and remaining uncertainty.

Prioritize working functionality over excessive investigation and documentation.
