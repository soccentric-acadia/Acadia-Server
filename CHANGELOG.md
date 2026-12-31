# Changelog

Notable changes to this repository, newest first.

## Unreleased

- Add the proprietary license notice, contributing guide, security policy and this changelog.
- tests: unit coverage for terminal RunState → run status mapping (IVV-021, IVV-045)
- ota: dispatch OtaUpdate with artifact URL + sha256, serve /api/v1/ota/{id}/artifact, ingest OtaStatus (IVV-020)
- ingest: LogBatchAck sent from the log writer after durable persist (IVV-067)
- rest(modules): expose ModuleInfo.modes; RunDispatcher reads nested config.test_names from Dashboard configs (IVV-005, IVV-031, IVV-026)
- grpc(HalService): streaming runs dispatch a real snapshot through RunDispatcher (common_config, monitoring, event condition); session id returned for Stop/Pause/Resume; ListModules reports modes (IVV-023, IVV-024, IVV-025)
- orchestration: RunDispatcher forwards common_config/monitoring/condition from the snapshot to ConfigureRun (IVV-025)
- ingest: ConfigureAck NACK fails the run instead of leaving it running forever (IVV-057)
- rest(sse): live-run events moved to the shared contract (run.start, module.transition, result, run.complete) on /api/v1/runs/{id}/events; /stream added as an alias; reconnect replays run.start, landed results and run.complete (IVV-027, IVV-028)
- ingest: map terminal batch RunState to run status (FAILED -> failed, CANCELLED -> cancelled) instead of always completed (IVV-021)

## 2026-12-27

- Standardise README and add getting started guide and system diagram

## 2026-12-23

- Switch license from MIT to AGPL-3.0, with a production license option

## 2026-12-04

- build: no-sudo make setup fetches Acadia-HAL; basecamp runs make only
- ci: install docker-buildx for BuildKit builds [skip ci]
- ci: set up Basecamp pipeline for a clean runner [skip ci]
- ci: tailor Basecamp pipeline to repo build flow [skip ci]
- build: make 'help' the default target

## 2026-12-03

- Remove .github folder [skip ci]
- Add Basecamp pipeline [skip ci]

## 2026-12-02

- build: make the Docker build the default make target

## 2026-12-01

- Initial public release of Acadia-Server
