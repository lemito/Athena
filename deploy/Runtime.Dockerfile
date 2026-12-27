# The service executable and generated files are produced by the native CMake build.
FROM ghcr.io/userver-framework/ubuntu-24.04-userver-base@sha256:def7b851c944aac722a99ba139a2bc853b0032fcf9d5d1cb944f200cdc0e3e09
ARG SERVICE
WORKDIR /app
ENV ATHENA_WEB_DIR=/app/web
COPY cmake-build-release/services/${SERVICE}/${SERVICE} /app/service
COPY cmake-build-release/services/${SERVICE}/config.yaml /app/config.yaml
COPY services/${SERVICE}/configs/config_vars.yaml /app/config_vars.yaml
COPY services/gateway/web /app/web
USER 65534:65534
ENTRYPOINT ["/app/service", "--config", "/app/config.yaml", "--config_vars", "/app/config_vars.yaml"]
