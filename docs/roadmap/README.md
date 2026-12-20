# Roadmap

[Current](current.md) owns the active milestone and remaining work. [Backlog](backlog.md) owns inactive version candidates and their dependencies. [Support matrix](../reference/support-matrix.md) owns implementation and validation status; [changelog](../../CHANGELOG.md) owns delivery history.

Version labels are candidate scopes without committed dates or release promises. Candidate scope is defined once, in current or backlog. The backlog groups candidates by area with a P0 to P2 priority that guides selection; priorities assign no version or date.

## Planning rules

- Each milestone has an objective, a reference application and observable exit criteria.
- Build the application with existing APIs where they fit; add widgets, host integration or runtime changes when the application needs them, and ship each piece complete with its tests and docs.
- Establish full-tree correctness before incremental invalidation or aggressive batching.
- Prioritize keyboard/gamepad operation, mixed Latin/Japanese text, and consumer-driven editor primitives.
- Measure representative applications before performance work.
- Keep only unfinished work in current and backlog. The pull request that implements an item removes it, or its delivered part, including fulfilled exit criteria, rather than rewriting it as a progress entry. Record delivery in the changelog and capability/validation scope in the support matrix; move candidates between backlog and current when scheduling changes.

Design pages own technical contracts. Milestones reference those pages and name acceptance outcomes without reproducing the contracts.
