# Getting started with Acadia-Server

## Prerequisites

- make and Docker, usable without sudo. `make setup` checks this and installs the buildx plugin if missing.
- Acadia-HAL next to this repository (the Makefile fetches it if missing).
- PostgreSQL, and settings based on `.env.example`.

## Build

```bash
make setup
make build   # x86 server build in Docker
```

## Run

Start it together with PostgreSQL and the Dashboard from the Acadia parent repository:

```bash
make up
```

## Test

```bash
make test    # unit tests in Docker, x86
make lint
```

## Troubleshooting

No known issues recorded.
