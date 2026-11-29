-- +goose Up
ALTER TABLE `auth_refresh_sessions` ADD COLUMN family_id Utf8;
ALTER TABLE `auth_refresh_sessions` ADD COLUMN revoked Bool;

-- +goose Down
ALTER TABLE `auth_refresh_sessions` DROP COLUMN revoked;
ALTER TABLE `auth_refresh_sessions` DROP COLUMN family_id;