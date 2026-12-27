# Acadia-Server

## Overview

Acadia-Server is the C++ backend of the Acadia test platform. It takes device streams over gRPC (port 50051), offers a REST API (port 8080) built on Drogon, and stores data in PostgreSQL.

## How it fits

![How Acadia-Server fits in](docs/diagrams/system.drawio.svg)

Acadia-Client connects to it over gRPC and Acadia-Dashboard calls its REST API. It generates gRPC code from the protos in Acadia-HAL, and the Acadia repository's Compose file builds it.

## Getting started

See [Getting started](docs/getting-started.md).

More detail: [overview](docs/overview.md).

## License

Dual licensed: AGPL-3.0-only (see [LICENSE](LICENSE)), or a production license for closed-source products (contact info@soccentric.com). Third-party code keeps its own license.
