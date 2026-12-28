-- +goose Up
CREATE TABLE `agenthub_job_runs` (
    workspace_id Utf8 NOT NULL,
    session_id Utf8 NOT NULL,
    request_id Utf8 NOT NULL,
    attempt Int64,
    device_id Utf8,
    started_at_us Int64,
    PRIMARY KEY (workspace_id, session_id)
);
-- +goose Down
DROP TABLE `agenthub_job_runs`;
