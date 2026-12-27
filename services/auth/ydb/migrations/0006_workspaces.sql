-- +goose Up
CREATE TABLE `workspaces` (
    id Utf8 NOT NULL,
    owner_id Utf8 NOT NULL,
    kind Utf8 NOT NULL,
    created_at Timestamp NOT NULL,
    PRIMARY KEY (id)
);

CREATE TABLE `workspace_members` (
    workspace_id Utf8 NOT NULL,
    user_id Utf8 NOT NULL,
    role Utf8 NOT NULL,
    active Bool NOT NULL,
    PRIMARY KEY (workspace_id, user_id)
);

-- +goose Down
DROP TABLE `workspace_members`;
DROP TABLE `workspaces`;
