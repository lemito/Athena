-- +goose Up
CREATE TABLE `auth_outbox` (
    event_id Utf8,
    event_type Utf8,
    event_version Uint32,
    aggregate_id Utf8,
    payload Utf8,
    occurred_at Timestamp,
    published_at Timestamp NULL,
    PRIMARY KEY (event_id),
    INDEX pending_index GLOBAL ON (published_at)
);

-- +goose Down
DROP TABLE `auth_outbox`;