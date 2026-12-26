-- +goose Up
ALTER TABLE `auth_outbox` ADD COLUMN lease_id Utf8;
ALTER TABLE `auth_outbox` ADD COLUMN lease_until Timestamp;

-- +goose Down
ALTER TABLE `auth_outbox` DROP COLUMN lease_until;
ALTER TABLE `auth_outbox` DROP COLUMN lease_id;
