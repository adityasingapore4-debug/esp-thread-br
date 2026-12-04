# OTBR Gateway — architecture reference

## Shared architecture reference — staged D7 migration

The private shared architecture repository is `adityasingapore4-debug/universal-node-architecture`, normally checked out at `~/development/projects/universal-node-architecture`.

Before architecture-sensitive work, verify the shared checkout against the reviewed remote main revision; read `docs/AUTHORITY.md` and `docs/consolidation/CONSUMER_STARTUP.md`. While STATE is CANDIDATE, the firmware documentation branch `docs/adr091-local-integration` remains the shared authority. Once STATE is CANONICAL, resolve shared ADRs, project state, roadmap and traceability only from the shared repository. Do not fall back to old firmware snapshots or project attachments. If the authority marker or reviewed source cannot be verified, report BLOCKED/UNKNOWN.

The current shell-first/HIL-only override remains in force. Legacy architecture MCP lookup/read/compare must not be treated as authoritative after D7 until separately configured and validated. Preserve implementation roots, local instructions, existing write scope, frozen ADRs and HIL configuration. No automatic merge, new wire contract or implementation authorization follows from this reference.

Reviewed preparation revision: `5114952b69d70ab4a718462bfab5b53cac3fe4f2` (migration evidence, not a permanently pinned future task revision).

## Repository boundary

This repository owns Gateway implementation and target-specific build, test and integration documentation. Do not modify Universal Node firmware or Companion without explicit authorization.

Keep edits localized. Do not redesign architecture, bypass authorization or create parallel ownership. Report architecture conflicts. Never claim validation passed without observed evidence. Follow applicable local instructions and the user's explicit task scope.
