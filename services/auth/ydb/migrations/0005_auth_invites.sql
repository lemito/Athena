-- +goose Up
CREATE TABLE `auth_invites` (
    code_hash Utf8,
    created_at Timestamp,
    expires_at Timestamp,
    used_at Timestamp NULL,
    used_by Utf8 NULL,
    revoked Bool,
    PRIMARY KEY (code_hash)
);

-- +goose Down
DROP TABLE `auth_invites`;
