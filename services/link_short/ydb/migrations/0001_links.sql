-- +goose Up
-- +goose StatementBegin
CREATE TABLE `links` (
    id Utf8,
    long_url Utf8,
    short_code Utf8,
    owner_id Utf8,
    created_at Timestamp,
    PRIMARY KEY (id),
    INDEX short_code_index GLOBAL ON (short_code)
);
-- +goose StatementEnd

-- +goose Down
-- +goose StatementBegin
DROP TABLE `links`;
-- +goose StatementEnd