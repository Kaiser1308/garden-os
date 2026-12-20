# Garden OS — instructions for coding agents

Read this file, README.md, docs/PRODUCT.md, docs/ARCHITECTURE.md, docs/DATA_MODEL.md, docs/AUTOMATION_ENGINE.md, docs/API_SPEC.md, docs/HARDWARE.md, docs/UI_UX.md, docs/TEST_PLAN.md and docs/ROADMAP.md before editing. These documents consolidate approved conversation designs; unresolved details and proposed defaults are marked. No external service is needed for the product runtime.

## Current task
Continue from the existing source, not a rewrite. M0–M6c are done at host + build + simulation level (see README "Trạng thái hiện tại" and docs/ROADMAP.md "Issue map"). Do **not** redo M2/M3 or the old "Next sprint M2" text. Pick the next issue not blocked by a dependency using the Issue map order (list issues with `gh issue list`), read its acceptance criteria, work on its own branch, add regression tests, and follow the PR checklist in docs/ROADMAP.md. First run `sh tests/run.sh` and `pio run`; report failures honestly. Report PASS/FAIL/BLOCKED per category, never claim hardware results that were not obtained. Ask the owner before any deployment to actual valves, flashing a board, or changes that require physical wiring. No GPIO upload without explicit owner permission.

## Working guidelines
- Với những tính năng chưa quen thuộc, đừng vội viết code từ đầu. Hãy tìm kiếm các dự án mã nguồn mở trên GitHub, so sánh những cách triển khai khác nhau rồi mới bắt đầu thực hiện.

## Non-negotiable invariants
- This is LED-only firmware until physical safety acceptance; retain the compile-time guard. Do not remove it merely to enable production.
- Boot/reset outputs OFF. Default prototype lock requires explicit unlock. No replay of tasks interrupted by power loss. STOP takes priority even if normal queue full.
- All starts go through one authoritative engine; only the driver writes valve GPIO. One active zone maximum. Every activation has a bounded monotonic deadline. No long blocking delay. Keep safety path independent of slow HTTP/log/flash operations; measure response latency before field deployment.
- Validate all inputs, IDs, relations, GPIO allowlist, durations, budgets and revision. No duplicate active/queued tasks for same zone; no ID reuse. No dangling executable references. Critical config changes stop/revalidate relevant tasks. Persist before reporting config success.
- No cloud/backend/AI/voice/pump/tank control or sensor dependencies in V1. Do not introduce frameworks or services that require Internet at runtime. Never claim water flow or reserve is verified without sensors.
- User-facing UI in Vietnamese; source identifiers in English. Keep current tests passing and add regressions for each change. Do not hardcode secrets; do not expose API to public Internet.

## Simulation gate (mandatory when feasible)
Every milestone that changes firmware, pin mapping, serial protocol or safety behaviour must, before being reported done: (1) `sh tests/run.sh`, (2) `pio run`, (3) `sh simulation/run.sh` (exit 0 PASS / 1 FAIL / 2 BLOCKED; also `node --test simulation/test/runner.test.mjs` when the runner changes; Velxio virtual lab: self-hosted Docker + Node >= 22, no account or token; simulates the Velxio-toolchain build of the same sources), and add/adjust scenarios in `simulation/scenarios/` for the new behaviour. Keep `diagram.json`, `docs/SIMULATION.md` pin table and wiring SVGs in sync with code. If Docker/Node/Velxio is missing or the container will not start, report "simulation BLOCKED" explicitly; never report a simulation pass that was not run. Always report host unit, ESP32 build, simulation, LED-bench and hydraulic results as separate lines. Simulation never substitutes for hardware acceptance.

## Deliverables per milestone
Working source, tests and reproducible commands, updated docs/ROADMAP.md with actual status, known limitations, and concise change summary. Distinguish host tests, ESP32 build, on-board LED tests and actual hydraulic tests. Proposed defaults are not crop prescriptions. Consult docs/HARDWARE.md before specifying components.
