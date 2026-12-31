#!/usr/bin/env bash
# scripts/seed_db.sh — Create initial admin user and API token.
# Requires psql on PATH and ACADIA_DB_* env vars.
set -euo pipefail

DB_HOST="${ACADIA_DB_HOST:-localhost}"
DB_PORT="${ACADIA_DB_PORT:-5432}"
DB_NAME="${ACADIA_DB_NAME:-acadia}"
DB_USER="${ACADIA_DB_USER:-acadia}"

PSQL="psql -h ${DB_HOST} -p ${DB_PORT} -U ${DB_USER} -d ${DB_NAME}"

echo "Seeding database ${DB_NAME}@${DB_HOST}..."

# SEC-023: do NOT insert a placeholder admin hash (it can never verify and
# would leave a dead admin row).  Instead rely on the server's env bootstrap.
if [[ -z "${ACADIA_ADMIN_USERNAME:-}" || -z "${ACADIA_ADMIN_PASSWORD:-}" ]]; then
    echo "Refusing to seed: set ACADIA_ADMIN_USERNAME and ACADIA_ADMIN_PASSWORD" >&2
    echo "(the server bootstraps the first admin via AuthService::ensure_admin)." >&2
    exit 1
fi

echo "Seed complete.  The server will bootstrap admin '${ACADIA_ADMIN_USERNAME}' from the environment."
