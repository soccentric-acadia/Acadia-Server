# Acadia-Server

Test orchestration and result server for Raspberry Pi 5 and CM5 boards.

Acadia-Server is a C++20 service. It sends test runs to boards running `Acadia-Client`, collects their results and logs over gRPC, stores them in PostgreSQL, and serves `Acadia-Dashboard` through a REST API. It is for engineers who validate Acadia boards.

## Features

- Test runs sent to connected boards, with live results and logs
- Board list, test configurations, templates, schedules and thresholds
- Baselines, run comparison, reports and export
- User accounts with the roles admin, operator and viewer, scoped API tokens, and an audit log
- Optional TLS for REST and gRPC, and a shared token for board connections
- Update (OTA) artifacts with optional signature check
- Alerts, email notifications, retention, backup, and health and metrics endpoints

## Status

Unit tests cover the services, API and gRPC code. This repository does not record a run with a physical board.

Known gaps:

- **First start on an empty database is expected to fail.** The migration runner (`src/db/MigrationRunner.cc`) reads the column `checksum` before migration `0023` adds it. This was found by reading the code.
- `docker/Dockerfile.production`, which the Compose file of the `Acadia` repository uses, does not include the protos from `Acadia-HAL`, so that image build is expected to fail.
- `scripts/run_dev.sh` starts `build/debug/acadia-server`, but the build writes the program to `build/debug/bin/`.
- Nothing listens on the metrics port 9100. Metrics are at `/metrics` on the REST port.

## Quick start

You need:

- A Linux PC (x86-64) with Docker usable without `sudo`, GNU Make and Git
- Network access for the container image and the first build
- `Acadia-HAL` next to this repository. `make setup` clones it if it is missing

```bash
git clone https://github.com/soccentric-acadia/Acadia-Server.git
cd Acadia-Server
make setup
make build
make test
```

The program is `build/docker/bin/acadia-server`, built for Ubuntu 22.04. To run it you need a PostgreSQL database and the settings below; `docker/docker-compose.yml` starts only the database. See Status for the first-start problem.

## Configuration

The server reads environment variables. [.env.example](.env.example) lists them all and [docs/security.md](docs/security.md) explains the security settings.

| Variable | Meaning |
|---|---|
| `ACADIA_SESSION_SECRET` | **Required**, at least 32 characters. Use your own random value |
| `ACADIA_STREAM_TOKEN` | **Required.** Token that boards send. `ACADIA_ALLOW_OPEN_STREAM=1` turns the check off, for isolated networks only |
| `ACADIA_DB_*` | Database host, port, name, user, password and SSL mode. Set your own password |
| `ACADIA_ADMIN_USERNAME`, `ACADIA_ADMIN_PASSWORD` | Create the first administrator |
| `ACADIA_TLS_CERT_PATH`, `ACADIA_TLS_KEY_PATH` | Certificate and key for REST and gRPC |
| `ACADIA_GRPC_LISTEN`, `ACADIA_HTTP_LISTEN` | Listen addresses (`0.0.0.0:50051`, `0.0.0.0:8080`) |
| `ACADIA_REGISTRY_PATH` | Test module list. Set it to `../Acadia-HAL/protos/registry/modules.yaml` |
| `ACADIA_OTA_SIGNING_KEY_PATH` | When set, update artifacts must have a valid signature |
| `ACADIA_SMTP_*` | Mail server and recipient for notifications |
| `ACADIA_CORS_ORIGINS` | Web addresses that may call the API |
| `ACADIA_LOG_LEVEL` | Log detail (`info`) |

Without a certificate, REST and gRPC are not encrypted. Set up TLS before you use the server outside an isolated network.

## Interfaces

| Port | Protocol | Used by |
|---|---|---|
| 50051 | gRPC | Acadia-Client |
| 8080 | HTTP or HTTPS (REST and SSE) | Acadia-Dashboard, scripts, monitoring |

REST paths start with `/api/v1`:

| Area | Paths |
|---|---|
| Sign-in, users, audit | `/auth/...`, `/users`, `/audit` |
| Boards and test modules | `/boards`, `/target`, `/modules` |
| Runs, results, reports | `/runs` |
| Logs | `/logs` |
| Configurations, templates, thresholds | `/configs`, `/templates`, `/thresholds` |
| Schedules, alerts, notifications | `/schedules`, `/alerts`, `/notifications` |
| Retention, updates, backup | `/settings/retention`, `/ota`, `/backup` |

`/healthz`, `/readyz` and `/metrics` have no prefix. gRPC offers `ClientService.Connect` for boards and `HalService`; the messages are in `Acadia-HAL/protos`.

### Database

The schema is in `migrations/`, 23 SQL files applied in name order at start and recorded in `schema_migrations`. Add a new numbered file for a change; the server warns if an applied file was edited.

## Commands

| Command | What it does |
|---|---|
| `make setup` | Check Docker, add missing plugins, clone `Acadia-HAL` if it is absent |
| `make build` | Build the server for x86-64 in Docker |
| `make test` | Build, then run the tests with CTest |
| `make docker-build`, `make docker-test` | The same for ARM64, in an emulated container |
| `make docker-shell-server` | Open a shell in the x86-64 build container |
| `make format`, `make lint` | Format with clang-format, check with cppcheck |
| `make doc` | Generate the Doxygen documentation |
| `make ci` | Setup, ARM64 build and test, lint |
| `make deploy`, `make run-a` | Copy a build to boards and run a program there. Set `IP_A`, `IP_B`, and either `ACADIA_TARGET_SSH_KEY` or `ACADIA_TARGET_USER` and `ACADIA_TARGET_PASS` |
| `make clean` | Remove `build/` |
| `make version` | Print the version |
| `make help` | List all targets (default) |

## Testing

`make test` runs the GoogleTest suites. The integration tests for boards and migrations need a PostgreSQL database; they are skipped unless `ACADIA_TEST_DSN` is set.

## Repository layout

| Path | Contents |
|---|---|
| `src/` | Server: gRPC, REST, orchestration, repositories, database |
| `migrations/` | PostgreSQL schema |
| `tests/` | Unit, integration and older tests |
| `docker/` | Container and Compose files |
| `cmake/`, `scripts/`, `tools/` | Build, development and check helpers |
| `etc/`, `internal/` | Older configuration code, not used by the server |
| `docs/` | Security, overview and diagram |

## How it fits

![How Acadia-Server fits in](docs/diagrams/system.drawio.svg)

Acadia-Client connects to it over gRPC and Acadia-Dashboard calls its REST API. It generates gRPC code from the protos in Acadia-HAL, and the Acadia repository's Compose file builds it.

## Documentation

- [Security settings](docs/security.md)
- [Overview](docs/overview.md)
- [Getting started](docs/getting-started.md)
- [Changelog](CHANGELOG.md)

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). Report security problems as described in [SECURITY.md](SECURITY.md), not in a public issue.

## License

Dual licensed: AGPL-3.0-only ([LICENSE](LICENSE)) or a [proprietary license](LICENSE-PROPRIETARY.md). Third-party code keeps its own license.
