---

name: checkpoint
description: Record verified IMUS development progress and prepare a concise handoff for the next session.

---
IMUS Development Checkpoint

Create a development checkpoint for the current IMUS session.

1. Review the session

Review the work performed during this session.

Identify:

- Completed work.
- Files created or modified.
- Tests executed and their actual results.
- Remaining work.
- Known blockers.
- Decisions made.
- Unresolved questions.

Do not assume that an attempted change was successful.

2. Update context files

Update the following files only when necessary.

session.md

Always update this file with:

- Current task.
- Completed progress.
- Files changed.
- Tests and results.
- Remaining work.
- Known blockers.
- Next recommended action.

status.md

Update only when implementation status has changed.

architecture.md

Update only when reliable evidence establishes a meaningful architectural fact.

decisions.md

Update only when an architectural decision has actually been made or an existing decision has changed.

project.md

Update only when the project's purpose, scope or objectives have materially changed.

3. Evidence rules

- Distinguish VERIFIED, PARTIAL, NOT IMPLEMENTED and UNKNOWN.
- Never turn assumptions into verified facts.
- Do not claim tests passed unless they were executed successfully.
- Preserve existing architectural decisions.
- Do not document proposed changes as implemented.
- Keep benchmark observations separate from semantic correctness claims.

4. Minimize context overhead

- Make targeted edits rather than rewriting entire documents.
- Avoid duplicating information across context files.
- Keep session.md concise.
- Remove obsolete temporary information when appropriate.
- Preserve useful debugging information only when it helps future work.

5. Final report

After updating the files, report:

1. Files updated.
2. Verified progress.
3. Tests executed and results.
4. Remaining work.
5. Unresolved uncertainty.
6. Recommended next action.

Do not modify unrelated source files.

Do not commit changes unless explicitly requested.
