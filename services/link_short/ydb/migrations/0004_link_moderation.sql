-- +goose Up
ALTER TABLE `links` ADD COLUMN disabled Bool;

-- +goose Down
ALTER TABLE `links` DROP COLUMN disabled;
