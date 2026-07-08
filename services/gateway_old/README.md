# API Gateway

REST → gRPC proxy gateway with JWT auth, YAML config, and hot reload.

## Requirements

- Go 1.22+
- Environment variables for secrets (never stored in YAML)

## Quick Start

```bash
# Set required secrets
export GATEWAY_JWT_SECRET="your-hs256-secret-or-rs256-pem"
export GATEWAY_ADMIN_TOKEN="some-secret-token"

# Start gateway
go run ./cmd/main.go
```

Server listens on `:8080` (override with `GATEWAY_PORT`).

## Configuration

Config is in `configs/config.yaml`. Secrets live in env vars referenced by the YAML:

```yaml
server:
  port: 8080
  admin_token_env: "GATEWAY_ADMIN_TOKEN"  # env var name, not the value

auth:
  jwt_secret_env: "GATEWAY_JWT_SECRET"    # env var name
  jwt_algorithm: "HS256"                  # HS256, RS256, ES256

services:
  - name: link_short
    transport: grpc_reflect               # grpc_reflect | rest | broker
    address: "localhost:50051"
    default_timeout_ms: 3000
    routes:
      - path: /links
        method: POST
        target: "link_shortener.LinkShortener/CreateLink"
        auth_required: true

      - path: /links/{code}
        method: GET
        target: "link_shortener.LinkShortener/FollowLink"
        auth_required: false
        path_params:
          code: short_code                # {code} → field short_code in gRPC message

      - path: /links/{code}
        method: DELETE
        target: "link_shortener.LinkShortener/DeleteLink"
        auth_required: true
        path_params:
          code: short_code
        timeout_ms: 5000                  # overrides service default
```

Config can be reloaded at runtime via file change (not yet implemented) or `POST /admin/reload` (not yet implemented).

## Endpoints

| Method | Path          | Auth Required | Description      |
|--------|---------------|---------------|------------------|
| GET    | /health       | no            | Health check     |
| *      | per config    | per route     | Proxy to backend |

## JWT Claims

Required claim: `user_id` (string). The gateway extracts it from the validated token and forwards it to the backend in gRPC metadata as `x-user-id`.

Supported algorithms: HS256, HS384, HS512, RS256, RS384, RS512, ES256, ES384, ES512.

## Transport Architecture

The gateway abstracts backend transport via the `Invoker` interface (`internal/transport/invoker.go`):

- **grpc_reflect** (`internal/transport/grpc_reflect.go`) — the primary implementation. Uses gRPC Server Reflection to dynamically resolve method descriptors and invoke RPCs. **Backend must register reflection** (`reflection.Register(s)`).
- **rest** (`internal/transport/rest.go`) — reserved, not yet implemented.
- **broker** (`internal/transport/broker.go`) — reserved, not yet implemented.

## Project Structure

```
services/gateway/
├── cmd/main.go              # entry point, graceful shutdown
├── internal/
│   ├── config/              # YAML parsing, validation, env secrets
│   ├── transport/           # Invoker interface + implementations
│   ├── registry/            # service registry (name → invoker + routes)
│   ├── proxy/               # request orchestration, status mapping
│   ├── middleware/          # JWT auth + structured logging (zap)
│   ├── router/              # HTTP routing with path params
│   └── watcher/             # hot reload (fsnotify, not yet implemented)
├── integration/             # E2E tests
├── configs/config.yaml      # example config
└── go.mod
```
