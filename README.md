# Athena

Athena is memory archive: link shortener, photo/video hosting, notes

C++ and Go microservices monorepo.

## Services

| Service          | Description                                                                 |
|------------------|-----------------------------------------------------------------------------|
| **gateway**   | API gateway for clients. Authorization and routing. |
| **link_short**   | URL shortening service. Stores links, tracks clicks, and collects click analytics. |
| **bookkeeper**   | Notes service (Bookkeeper & Notes). Storage, categorization, and search of notes. |
| **photo_storage**| Photo/GIF storage on top of YTsaurus (planned).                             |
| **profile**      | User profile and authentication (planned).                                  |

## Build

Build system is yet to be decided. Options under consideration:

- **CMake** — the current userver template in `link_short` uses CMake.
- **yatool (ya.make)** — build system, root `ya.make` exists.
- **Bazel** — root `MODULE.bazel` exists, pending configuration.

Each service should be buildable independently. Shared libraries go into [`library/`](library/), utilities into [`utils/`](utils/).

