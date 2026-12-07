# Task 09.0 - Tests, CI, and Documentation

**Parent milestone:** [Milestone 0002 - Admin Console](/docs/roadmap/0002-admin_console/plan.md)
**Status:** ✅ Complete

## Scope

Add the cross-cutting test infrastructure, CI wiring, and documentation that ties
together everything built in tasks 01.0–08.0: the frontend e2e smoke suite across
login -> dashboard -> permissions -> URL-pairs against the loopback admin listener,
a CI workflow running the decoupled frontend jobs plus backend
build/unit/integration/**contract** jobs, and the `docs/admin-console/` reference
(plus regenerating the public `docs/api/README.md`, the `docs/commands/README.md`
`### 3.7` catalog block, and the CLAUDE.md/ARCHITECTURE.md security+listener
statements). See [ADR 0004 §13](/docs/adr/0004-admin-console-reconciliation.md).

## Subtasks

| # | Document | Status | Blocks |
|---|----------|--------|--------|
| 01 | [Frontend test infrastructure](01-frontend-test-infrastructure.md) | ✅ Complete | none |
| 02 | [Backend test groups and CI](02-backend-test-groups-and-ci.md) | ✅ Complete | none |
| 03 | [Documentation](03-documentation.md) | ✅ Complete | none |

## Depends on

- **Every prior task (01.0–08.0)** at least scaffolded — the e2e specs and
  documentation exercise the full login -> dashboard -> explorer -> exports flow,
  so in practice this task finishes last.

## Key constraints

- The backend test groups (`tests/unit/admin/`, `tests/integration/admin/`,
  `tests/contract/admin/`, `tests/unit/fingerprint/`, `tests/integration/tracking/`,
  `tests/fixtures/fingerprints/`) are created by tasks 01.0–08.0's own test
  subtasks (CTest prefixes `admin__`/`fingerprint__`/`tracking__` via
  `register_labeled_cpp_tests`); this task wires them into CI and audits
  completeness, it does not create them.
- Frontend tests stay decoupled from CMake/CTest (their own npm scripts: the five
  CI-driving scripts `lint`, `typecheck`, `test`, `build`, `e2e`); backend CI adds
  a `contract` job for the admin repository suites (ADR 0004 §13).
- CI path filters match the amended plan File map (`web/admin/`, `web/tracker/`,
  `src/admin/`, `src/fingerprint/`, `src/tracking/`, the new storage adapters/
  migrations, and `docs/roadmap/0002-admin_console/`).
- `docs/admin-console/` must explain first-admin creation (the CLI), fingerprint
  provider configuration (env), the unified audit trail, and the masking matrix;
  it links to ADR 0004 / plan.md, not the seven unwritten supporting specs.
