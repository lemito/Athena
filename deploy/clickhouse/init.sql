CREATE DATABASE IF NOT EXISTS athena;

CREATE TABLE IF NOT EXISTS athena.link_clicks (
    link_id String,
    event_id String,
    occurred_at DateTime('UTC'),
    ingested_at DateTime('UTC') DEFAULT now()
) ENGINE = MergeTree
PARTITION BY toYYYYMM(occurred_at)
ORDER BY (link_id, occurred_at, event_id)
TTL occurred_at + INTERVAL 90 DAY DELETE;

CREATE TABLE IF NOT EXISTS athena.analytics_coverage (
    started_at DateTime('UTC')
) ENGINE = MergeTree ORDER BY started_at;

INSERT INTO athena.analytics_coverage
SELECT now() WHERE NOT EXISTS (SELECT 1 FROM athena.analytics_coverage);

CREATE USER IF NOT EXISTS athena_reader IDENTIFIED WITH no_password;
CREATE USER IF NOT EXISTS athena_writer IDENTIFIED WITH no_password;
GRANT SELECT ON athena.* TO athena_reader;
GRANT INSERT ON athena.link_clicks TO athena_writer;
