# Athena and upstream userver

## Source selection

A local checkout at `third_party/userver` or `ATHENA_USERVER_SOURCE_DIR` takes precedence.
CMake uses its current contents without a Git operation, including for a source archive.
A missing explicit path is an error. When the default checkout is absent, Athena and CI
use the official [develop snapshot](../../cmake/userver-pins.cmake). Update the snapshot
after checking a new revision locally. Neither path applies vendor patches.

The initial upstream revision is `edee11d6e463a13fd5a22de55d1feaf3a3215aa8` (3.4-rc).
The following checks apply to that revision.

## Gateway

- Chaotic rejects HTTP bearer requirements during translation. The public
  [OpenAPI spec](../../schemas/gateway/openapi.yaml) keeps them. At configure time,
  [prepare_openapi.py](../../services/gateway/prepare_openapi.py) checks the corresponding
  static middleware configuration and emits an input for Chaotic in the build directory.
  The build must fail if a protected operation loses JWT validation or the public redirect
  requires authentication. After building, validate the final merged routes and middleware:

  ```bash
  python3 services/gateway/prepare_openapi.py schemas/gateway/openapi.yaml cmake-build-release/services/gateway/config.yaml --check-merged
  ```

  CI runs this check after generation; a changed method, path or auth policy fails the job.
- The standard userver auth middleware invokes `JwtCheckerFactory`. Its checker validates
  the credential and stores Athena's string user ID in a typed `RequestContext` tag.
  The gateway derives the downstream identity exclusively from that tag. The internal
  trust boundary still needs the end-to-end checks in the v1 plan.
- Chaotic registers its client and discovers per-handler dependencies via `deps[tag]`.
  Keep the factories container. Manual registrations through `dependencies::impl`
  can duplicate generated registrations.
- In this revision the generated client omits the HTTP verb. GET requests use the
  generated client with the follow-redirects middleware disabled. POST and DELETE
  use the userver HTTP client with explicit methods and generated request and response
  codecs. Retire these two wrappers once the generated client passes the method checks
  in [test_links.py](../../services/gateway/tests/test_links.py).
- Once Chaotic supports HTTP bearer, test the public schema directly, check the auth
  type generated for all operations and remove the schema projection in the same change.

## Runtime and test coverage

- Auth runs PBKDF2 on `password-task-processor` using `utils::Async`. Measure login
  latency, queue depth and impact on other requests before changing the worker count.
- Gateway probes both upstreams concurrently. Check readiness with either upstream down.
- YDB transactions and the Kafka consumer retain the existing outbox and deduplication
  semantics. The publisher uses `StartPeriodicTask` with component scopes. In testsuite
  mode with task control and the Kafka components enabled, invoke
  `periodic/athena-outbox` explicitly. In production userver schedules and stops the task.
- The release check includes code generation, CTest, then tests on an isolated deployment.
  Verify POST and DELETE methods, owner isolation, malformed or missing tokens, public 302
  without following the destination, and recovery after Kafka downtime.

## Building on a small development host

Build with `cmake --build --preset release -j 2`. If GCC exhausts memory while
compiling the YDB topic clients, configure the existing directory with
`cmake --preset release -DATHENA_LOW_MEMORY_BUILD=ON`. This disables debug
information for the topic and federated topic SDK targets and makes GCC collect compiler memory more often;
Release optimization remains enabled. The option defaults to OFF and does not
modify the userver checkout or the SDK sources. A preinstalled YDB SDK needs no
such override.

On a shared machine, `ulimit -v 1572864` before the build limits each process to
1.5 GiB of virtual memory so an oversized translation unit fails explicitly.
This limit may need adjustment for other compiler versions or linking; it is not
a guarantee about total system memory use. Keep build parallelism at `-j 2`.

### Local verification on Ubuntu 26.10

The December 24 local build uses GCC 13 with OpenSSL 4 and passes all eight CTest
groups, including 16 gateway, 13 link_short and 10 auth functional tests. The host
has several mixed binary dependencies; these local CMake cache overrides are
needed and are not part of the Ubuntu 24.04 release configuration:

- Build the installed GoogleTest sources with GCC 13:
  `USERVER_FORCE_DOWNLOAD_GTEST=ON`, `CPM_googletest_SOURCE=/usr/src/googletest`.
- Link the host's `/usr/lib/x86_64-linux-gnu/libstdc++.so.6` using
  `CMAKE_CXX_STANDARD_LIBRARIES`; the GCC 13 private runtime lacks symbols used
  by the installed gRPC library.
- Boost 1.87 in `/usr/local` needs actual ICU 74 libraries. The host's `.74`
  symlinks point to ICU 78, which is ABI incompatible. The official Ubuntu noble
  `libicu74_74.2-1ubuntu3_amd64.deb` was verified against SHA-256
  `d29c97a21a3e3254731cfac186e4d4e611e5e67d2c9a0430f6acfbd9acaefa2e`
  and extracted into `cmake-build-release/local-icu`. Local executable linker
  flags provide `--disable-new-dtags`, `-rpath` and `-rpath-link` for its library
  directory. No host library was replaced.
- librdkafka 2.5 refers to OpenSSL ENGINE symbols removed in OpenSSL 4. Ubuntu's
  librdkafka 2.14.2 packages were extracted into
  `cmake-build-release/local-rdkafka`; `RdKafka_VERSION`,
  `RdKafka_INCLUDE_DIRS_librdkafka_rdkafka_h` and `RdKafka_LIBRARIES_rdkafka`
  select those existing files. No dependency sources were patched.

For CTest, start a disposable instance of the pinned YDB image from `compose.yaml`
with hostname `localhost`, the same internal and published gRPC port, and a
loopback-only published address. Set `YDB_ENDPOINT=localhost:<port>` (without a
scheme) and `YDB_DATABASE=local` for CTest. This bypasses testsuite's automatic
floating YDB image. CI starts the same pinned image with a memory limit and
removes its container after testing. The deployment migration runner uses a
`grpc://` endpoint instead.

Native binaries from this host are not validated for the Ubuntu 24.04 runtime
image. A clean build and deployment on the release OS remain required.
