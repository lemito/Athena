-- +goose Up
CREATE TABLE `agenthub_jobs` (
    workspace_id Utf8 NOT NULL,
    request_id Utf8 NOT NULL,
    input_data Utf8,
    external_action Bool,
    job_state Utf8,
    attempt Int64,
    device_id Utf8,
    lease_until_us Int64,
    result_data Utf8,
    PRIMARY KEY (workspace_id, request_id)
);
-- +goose Down
DROP TABLE `agenthub_jobs`;
