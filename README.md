# Athena

Athena is memory archive: link shortener, photo/video hosting, notes

## Preffered tools, libraries and languages
*   Prefer std types and functions when they are available, otherwise write your own implementation.
*   If the implemented library is used in more than one service, move it to the shared library/<lang> directory
*   Use C++20 isocpp C++ Core Guidelines.
*   Format C++ with clang-format 18 or newer using the repository `.clang-format`
    (Google style, 80 columns). Use braces for all conditionals and loops,
    including single statements; keep each statement on its own line.

## Services and project structure 

| Service          | Description                                                                 |
|------------------|-----------------------------------------------------------------------------|
| **gateway**   | API gateway for clients. Authorization and routing. config.yaml for manage |
| **link_short**   | URL shortening service. Stores links, tracks clicks, and collects click analytics. |
| **bookkeeper**   | Notes service (Bookkeeper & Notes). Storage, categorization, and search of notes. |
| **photo_storage**| Photo/GIF storage on top of YTsaurus (planned).                             |
| **profile**      | User profile and authentication (planned).                                  |
| **proto** | General protobuf files |
| **docs** | Some docs and schemas for project.  |

## Build

Athena builds userver from source. CMake uses the current contents of
`third_party/userver` by default, or the checkout selected with
`-DATHENA_USERVER_SOURCE_DIR=/path/to/userver`. Local builds follow your
checkout without fetching or changing it. To update a clean local develop
branch, run `git -C third_party/userver pull --ff-only` and reconfigure.

Without a local checkout, CMake downloads the official userver-framework/userver
[snapshot](cmake/userver-pins.cmake). CI uses the same revision for the
dependency scripts. See [userver integration](docs/architecture/userver-compatibility.md)
for the gateway authentication and HTTP client compatibility checks.

The CI baseline uses Ubuntu 24.04, GCC 13, Python 3.12, OpenSSL 3 and the
userver YDB and Kafka dependencies. Install the system curl development
package (`libcurl4-openssl-dev` on Ubuntu) before configuring, especially
with OpenSSL 4. The curl 7.81 fallback fails to compile against OpenSSL 4.

```bash
make build
ctest --preset release
```

The preset writes to `cmake-build-release/`. Existing builds in `build/` can
be retained. Functional tests start YDB via the userver testsuite or connect
to a test instance specified by `YDB_ENDPOINT=host:port` and `YDB_DATABASE=local`.

Docker Compose runs Envoy and gateway on the private `athena` network. Envoy
resolves the `gateway` service name with `STRICT_DNS`, and gateway replicas can
be started with `docker compose up --scale gateway=2`. The public listener is
`http://localhost:8082`; gateway exposes `/ping` for liveness and `/ready` for
readiness. Set `ATHENA_GATEWAY_IMAGE` to the image built from the selected
profile before starting Compose.

The other build systems remain compatibility files:

- **CMake** — the current userver template in `link_short` uses CMake.
- **yatool (ya.make)** — build system, root `ya.make` exists.
- **Bazel** — root `MODULE.bazel` exists, pending configuration.

Each service should be buildable independently. Shared libraries go into [`library/`](library/), utilities into [`utils/`](utils/).

