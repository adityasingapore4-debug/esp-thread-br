# OTBR Gateway — architecture reference

## First-class Universal Node development — mandatory (2026-12-26)

Follow the [canonical development workflow](https://github.com/adityasingapore4-debug/universal-node-architecture/blob/main/docs/PROJECT_WORKFLOW.md) and [owner decision #28](https://github.com/adityasingapore4-debug/universal-node-architecture/issues/28). ESP32-C6 (integrated radio) and actual ESP32-S3 OTBR (external Thread RCP) are first-class Universal Node configurations. Gateway is a capability extension, not a separate architectural platform. Common features must consider both from design through implementation and acceptance; reuse one implementation of shared services and preserve ADR-084 host/radio separation. Common-feature milestones require both actual builds at exact shared firmware pins and focused physical evidence where platform differences materially affect the feature. Impact-based verification for small changes; no automatic flash/reset or duplicate physical testing. Scope evidence honestly; C6-only PASS is not cross-platform PASS.

Plan end-to-end features before decomposing work. Reconcile new decisions with frozen ADRs before implementation; report unresolved conflicts. Reopen accepted foundations only on concrete defects, changed requirements or material new evidence. Qualify each blocker by evidence and affected feature, and prefer the smallest safe solution using existing owners. Avoid repeated broad audits and speculative production machinery. Preserve explicit repository write scope, authentication, ownership, concurrency, durability and recovery. Earlier serial Gateway integration scheduling is superseded for common development; applicable activation and acceptance gates are not waived.

Use the real `examples/basic_thread_border_router` target and the shared firmware dependency; Gateway integration must participate in common feature work, not wait for C6 completion. Additional Wi-Fi/Border Router/adapters must not own separate Registry, identity or credential authority.


## Development-only audit, implementation and validation policy (2026-12-11)

The Universal Node platform is in active development. There are no production deployments, customer installations or customer-facing releases. Apply this development-stage perspective to every Codex audit, architecture assessment, implementation and validation task in firmware, OTBR Gateway and Flutter Companion unless the owner explicitly authorizes production/release work.

- Prefer the smallest correct solution, existing components, localized changes, resource efficiency and maintainability. Do not overengineer for hypothetical production scenarios.
- Do not add backward-compatibility or migration machinery solely to preserve obsolete experimental development schemas, protocols or persisted state. Prefer clean corrections and remove superseded code only within approved scope.
- A test-device Factory Reset and recommissioning may replace legacy-state migration, but destructive operations, erasure, reflashing and resets require explicit authorization; preserve unrelated work and data.
- Defer production-specific migration, downgrade/OTA compatibility, rollout and operational requirements to their approved roadmap milestones. Do not defer requirements that are necessary for the current feature's correctness or explicitly required by frozen ADRs.
- Preserve frozen architecture/ADRs, security and authentication boundaries, ownership, repository write scope, concurrency correctness, crash/power-loss durability, and existing safety and recovery safeguards. Development-only status does not authorize security bypasses, unsupported-state erasure, architecture changes, new wire allocations or production activation.
- Use focused tests and practical safe hardware validation appropriate to the development stage. Distinguish source findings, estimates, actual test evidence and unverified assumptions; never claim unexecuted validation passed.
- Include this development-only perspective in task prompts and reports; explicitly flag any production-only concern as deferred unless it is a current correctness blocker.

This policy changes development priorities, not architecture authority or authorization boundaries. Current tooling and branch policy follow the BC-7 section below.

## Canonical architecture and development workflow — BC-7

D7 is complete. The private shared repository `adityasingapore4-debug/universal-node-architecture` at `~/development/projects/universal-node-architecture` is canonical. Verify the exact reviewed revision; read [authority](https://github.com/adityasingapore4-debug/universal-node-architecture/blob/main/docs/AUTHORITY.md), [consumer startup](https://github.com/adityasingapore4-debug/universal-node-architecture/blob/main/docs/consolidation/CONSUMER_STARTUP.md), [workflow](https://github.com/adityasingapore4-debug/universal-node-architecture/blob/main/docs/PROJECT_WORKFLOW.md), canonical project state, roadmap, active milestone and applicable ADRs. No fallback to archived firmware documents or old attachments. Record exact architecture and implementation SHAs; missing authority: BLOCKED/UNKNOWN; conflicts: ARCHITECTURE CONFLICT, stop affected scope. Frozen ADRs remain authoritative.

One permanent project-owned branch: main. Temporary branches only with explicit owner approval, no force pushes, automatic merges or destructive Git operations. Authorized scope only, ordinary fast-forward updates. Preserve vendor refs, acceptance tags, dirty worktrees, stashes and recovery archives. Existing local recovery exceptions are not development branches. Main alone is not acceptance; use the canonical exact cross-repository baseline manifest and immutable milestone tags.

ChatGPT Project orchestrates, reviews and performs authorized straightforward GitHub edits; Codex CLI complex/local work. Use a GitHub issue or correction comment for complete handoff including model/effort, development-only scope, protected areas, exact SHAs, validation and stop conditions. Post full report with commits and actual results/not-run items to same issue, verify posting and leave OPEN for review. No automatic next milestone. Shell-first targeted source reads and normal CLI build/test tools. Direct authorized hardware access through Codex CLI preferred, HIL MCP optional when requested/required, never restart automatically. Other MCP servers only with explicit authorization; legacy architecture MCP is not authority until separately configured and validated. Official vendor docs explain vendor behavior, not Universal Node architecture.

## Repository boundary

This repository owns Gateway implementation and target-specific build, test and integration documentation. Do not modify Universal Node firmware or Companion without explicit authorization.

Keep edits localized. Do not redesign architecture, bypass authorization or create parallel ownership. Report architecture conflicts. Never claim validation passed without observed evidence. Follow applicable local instructions and the user's explicit task scope.

## Gateway implementation scope and workspace

Permanent Git root: `~/esp/projects/esp-otbr/esp-thread-br`; Universal Node example: `examples/basic_thread_border_router`. Default writes only to authorized Gateway example/project-owned integration; preserve Espressif/vendor source and upstream namespace unless explicitly authorized. Do not modify node firmware, Companion or canonical architecture without explicit scope. Verify actual pinned firmware dependency and local build configuration; use fresh build directory and preserve historical FC61 artifacts/caches. Do not infer FC61 qualification or production activation from other hardware targets. Reuse actual Gateway/Companion path and existing diagnostics; never bypass ADR-066 Gateway/Envelope ownership or introduce a direct OpenThread business path. Preserve ADR-091 Wi-Fi lifecycle, authorization, persistence and recovery invariants. No automatic flash, reset or production activation. Read example-level AGENTS and workflow.

BC-2A/BC-5 Gateway consolidation retained the accepted development tree at `d05edbfe6746e58561c14c35de9951de00259b10`; 35 audited old-main vendor-side commits recorded as ancestry without incorporating their source delta. Explicitly reconsider future vendor adoption; do not infer implementation from ancestry. Historical vendor flasher gitlink limitation remains outside the accepted FC61 baseline. Duplicate Gateway clone and local recovery refs remain preserved.

## Compact local validation output — mandatory (2026-12-27)

For development-only validation, capture verbose build/test stdout and stderr in private local logs from the first command. Use existing project-owned runners directly (already captured). For direct commands, source `tools/validation_capture.sh` from the Git root (or use its absolute path from the required build directory), then invoke `validation_capture_command "label" -- COMMAND ARG...` in the correct working directory. See `VALIDATION_OUTPUT.md`.

Report compact status, command/validation exit codes, significant warnings, skips, actual test counts where available, duration and local log path. Marker counts are not test totals. Inspect only bounded relevant diagnostics on failure or warning; never upload raw logs or secrets. Do not suppress failures, weaken required tests, change CI/machine-readable contracts, or infer PASS from missing output. On interruption check for surviving child processes before retrying; child-side partial log writes may be undetectable. Preserve hardware authorization and all frozen ADRs. This is a tooling policy, not milestone acceptance; see architecture issue #30.
