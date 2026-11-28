-- +goose Up
CREATE TABLE `auth_users` (
    id Utf8,
    email Utf8,
    password_salt Utf8,
    password_hash Utf8,
    created_at Timestamp,
    PRIMARY KEY (id),
    INDEX email_index GLOBAL ON (email)
);

CREATE TABLE `auth_refresh_sessions` (
    token_hash Utf8,
    user_id Utf8,
    session_id Utf8,
    created_at Timestamp,
    expires_at Timestamp,
    PRIMARY KEY (token_hash),
    INDEX user_id_index GLOBAL ON (user_id)
);

-- +goose Down
DROP TABLE `auth_refresh_sessions`;
DROP TABLE `auth_users`;
