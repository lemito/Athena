-- +goose Up
CREATE TABLE `link_codes` (
    short_code Utf8,
    created_at Timestamp,
    PRIMARY KEY (short_code)
);

-- +goose Down
DROP TABLE `link_codes`;
