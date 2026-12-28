#pragma once

namespace agenthub::jobs {

// The parameter declarations are YQL-specific. The local tests execute the
// same parameterized read and replacement against a temporary SQLite file.
inline constexpr char kKeyTypes[] = "DECLARE $w AS Utf8; DECLARE $id AS Utf8; ";
inline constexpr char kValueTypes[] =
    "DECLARE $input AS Utf8; DECLARE $external AS Bool; "
    "DECLARE $state AS Utf8; DECLARE $attempt AS Int64; "
    "DECLARE $device AS Utf8; DECLARE $until AS Int64; "
    "DECLARE $result AS Utf8; ";
inline constexpr char kLoad[] =
    "SELECT input_data,external_action,job_state,attempt,device_id,"
    "lease_until_us,result_data FROM `agenthub_jobs` "
    "WHERE workspace_id=$w AND request_id=$id";
inline constexpr char kStore[] =
    "REPLACE INTO `agenthub_jobs` "
    "(workspace_id,request_id,input_data,external_action,job_state,attempt,"
    "device_id,lease_until_us,result_data) "
    "VALUES ($w,$id,$input,$external,$state,$attempt,$device,$until,$result)";

// A fresh session can identify exactly one attempt. Re-check current device
// access and the session binding on every heartbeat and result.
inline constexpr char kRunTypes[] =
    "DECLARE $session AS Utf8; DECLARE $device AS Utf8; DECLARE $attempt AS "
    "Int64; ";
inline constexpr char kRunAccess[] = R"(
SELECT d.token_hash AS token_hash
FROM `agenthub_sessions` AS s
INNER JOIN `agenthub_devices` AS d
    ON d.workspace_id=s.workspace_id AND d.id=s.device_id
LEFT JOIN `agenthub_job_runs` AS r
    ON r.workspace_id=s.workspace_id AND r.session_id=s.id
WHERE s.workspace_id=$w AND s.id=$session AND s.device_id=$device
    AND d.revoked=false
    AND (($claim AND s.last_sequence=0 AND r.request_id IS NULL)
        OR (NOT $claim AND r.request_id=$id AND r.device_id=$device AND r.attempt=$attempt))
)";
inline constexpr char kBindRun[] =
    "INSERT INTO `agenthub_job_runs` "
    "(workspace_id,session_id,request_id,attempt,device_id,started_at_us) "
    "VALUES ($w,$session,$id,$attempt,$device,$now)";

}  // namespace agenthub::jobs
