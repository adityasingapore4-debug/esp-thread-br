# Universal Node Gateway — Project Workflow

This document applies to Universal Node development in the basic Thread Border Router example. The frozen Universal Node firmware ADRs remain the architecture authority; this document governs development process only.

## Development posture — hardware-first (2026-12-01)

**The entire Universal Node platform is under active development. There is no customer-facing product, production deployment, or customer installation yet.** This applies equally to node firmware, OTBR/Gateway, and the Companion app. Do not treat each development build as a customer release.

- Prioritize getting the actual feature working end-to-end through the intended firmware, Gateway, and Companion paths. Implement, build, flash/install on authorized development hardware, exercise the feature, inspect actual logs and behavior, then make localized corrections.
- Use focused host tests for affected contracts and important security, ownership, persistence, and concurrency invariants. Do not require exhaustive simulated SDK fault testing, full production qualification, or proof of every future lifecycle case before the first safe hardware experiment. Run existing relevant tests when practical.
- Prefer existing interfaces, workers, diagnostics, and HIL/serial tooling. Avoid separate synthetic backends, temporary provisioning interfaces, debugger fixtures, speculative optimization, and intermediate qualification layers unless a concrete need is established. Bugs and incomplete behavior are expected during development; record and debug them rather than indefinitely expanding foundation work.
- An unresolved boundary blocks the affected unsafe or irreversible operation, not unrelated safe implementation or hardware observation. Keep known unproven behavior explicitly gated where necessary; do not report unverified behavior as passing or committed. Escalate genuine architecture conflicts for user decision, not ordinary implementation difficulty.
- Distinguish implementation/build acceptance, initial hardware functionality, full feature acceptance, and production readiness. Report observed evidence, failures, unrun tests, deferred risks, and next action. Defer comprehensive fault injection, release hardening, and production-readiness qualification until the end-to-end feature works, unless an invariant or hardware safety issue requires earlier proof.
- Preserve frozen ADRs, protocol semantics, component ownership, repository write scopes, authentication, secret handling, and safe hardware recovery. Use disposable credentials where required; retain verified recovery artifacts before potentially destructive operations. No automatic merge, production activation, or silent architectural change. Any architectural change requires explicit user approval through the existing ADR process.

Priority order: working end-to-end functionality; debug actual hardware failures; complete integration; reliability and performance; security hardening and comprehensive qualification; production readiness. This ordering does not authorize deferring security invariants required by the frozen architecture.

This user-approved process clarification governs the timing and depth of development verification. Existing review, traceability, state reporting, commit, and architecture requirements remain in force. A development checkpoint may proceed to hardware testing without satisfying the final release definition of done; incomplete verification must remain visible and must not be represented as completed qualification.
