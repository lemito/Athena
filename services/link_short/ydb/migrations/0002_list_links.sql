-- +goose Up
ALTER TABLE `links` ADD COLUMN clicks Int64;
ALTER TABLE `links` ADD INDEX owner_links_index GLOBAL ON (owner_id, id);

-- +goose Down
ALTER TABLE `links` DROP INDEX owner_links_index;
ALTER TABLE `links` DROP COLUMN clicks;
