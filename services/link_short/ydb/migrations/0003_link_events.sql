-- +goose Up
CREATE TABLE `link_outbox` (
    event_id Utf8,
    event_type Utf8,
    event_version Uint32,
    aggregate_id Utf8,
    payload Utf8,
    occurred_at Timestamp,
    published_at Timestamp,
    lease_id Utf8,
    lease_until Timestamp,
    PRIMARY KEY (event_id),
    INDEX pending_index GLOBAL ON (published_at, occurred_at)
);

CREATE TABLE `processed_link_events` (
    event_id Utf8,
    processed_at Timestamp,
    PRIMARY KEY (event_id)
);

CREATE TABLE `link_event_quarantine` (
    topic Utf8,
    partition_id Int32,
    message_offset Int64,
    reason Utf8,
    PRIMARY KEY (topic, partition_id, message_offset)
);

-- +goose Down
DROP TABLE `link_event_quarantine`;
DROP TABLE `processed_link_events`;
DROP TABLE `link_outbox`;
