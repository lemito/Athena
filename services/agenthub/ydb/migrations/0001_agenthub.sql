-- +goose Up
CREATE TABLE `agenthub_devices` (
    workspace_id Utf8 NOT NULL,
    id Utf8 NOT NULL,
    name Utf8,
    platform Utf8,
    agent_version Utf8,
    token_hash Utf8,
    revoked Bool,
    created_at Int64,
    PRIMARY KEY (workspace_id, id)
);
CREATE TABLE `agenthub_sessions` (
    workspace_id Utf8 NOT NULL,
    id Utf8 NOT NULL,
    device_id Utf8,
    title Utf8,
    provider Utf8,
    last_sequence Int64,
    created_at Int64,
    PRIMARY KEY (workspace_id, id)
);
CREATE TABLE `agenthub_events` (
    workspace_id Utf8 NOT NULL,
    session_id Utf8 NOT NULL,
    sequence Int64 NOT NULL,
    event_id Utf8,
    kind Utf8,
    payload Utf8,
    PRIMARY KEY (workspace_id, session_id, sequence)
);
CREATE TABLE `agenthub_event_ids` (
    workspace_id Utf8 NOT NULL,
    session_id Utf8 NOT NULL,
    event_id Utf8 NOT NULL,
    sequence Int64,
    PRIMARY KEY (workspace_id, session_id, event_id)
);
-- +goose Down
DROP TABLE `agenthub_event_ids`;
DROP TABLE `agenthub_events`;
DROP TABLE `agenthub_sessions`;
DROP TABLE `agenthub_devices`;
