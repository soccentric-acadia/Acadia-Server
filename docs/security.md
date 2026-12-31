# Security configuration

Production deployments should configure the following environment variables
(see `.env.example` for defaults).

## Roles (RBAC)

Users carry a role: `admin`, `operator` or `viewer`.

- `admin` — everything, including user management, settings and backup.
- `operator` — mutation of runs, configs, templates, schedules, OTA, alerts, boards.
- `viewer` — read-only.

API tokens may be scoped (`read`, `write`, `admin`); the effective role is the
intersection of the token's scopes and the owner's role.

## Required settings

| Variable | Purpose |
|---|---|
| `ACADIA_SESSION_SECRET` | >= 32 chars; required (startup fails otherwise). |
| `ACADIA_STREAM_TOKEN` | Shared token for the gRPC board control stream. Required unless `ACADIA_ALLOW_OPEN_STREAM=1` (dev only). |
| `ACADIA_DB_SSLMODE` | Set `require`/`verify-full` to use TLS to PostgreSQL. |
| `ACADIA_TLS_CERT_PATH` / `ACADIA_TLS_KEY_PATH` | PEM cert/key to serve gRPC and HTTP over TLS. |
| `ACADIA_COOKIE_SECURE=1` | Sets the Secure flag on the session cookie (HTTPS only). |
| `ACADIA_TRUSTED_PROXIES` | Comma-separated proxy IPs allowed to set `X-Forwarded-For` for login rate limiting. |

## Notes

- Session tokens are stored hashed (SHA-256) in the database.
- Login attempts are rate-limited per IP and locked out per user (shared via Postgres).
- Audit and notification payloads are JSON-escaped.
- OTA artifacts are signature-verified when `ACADIA_OTA_SIGNING_KEY_PATH` is set.
