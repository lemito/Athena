-- +goose Up
CREATE TABLE `analytics_event_quarantine` (
    consumer_group Utf8,
    topic Utf8,
    partition_id Int32,
    message_offset Int64,
    reason Utf8,
    PRIMARY KEY (consumer_group, topic, partition_id, message_offset)
);

-- +goose Down
DROP TABLE `analytics_event_quarantine`;
