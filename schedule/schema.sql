PRAGMA foreign_keys=ON;
BEGIN IMMEDIATE;
CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY, value TEXT NOT NULL);
INSERT OR IGNORE INTO meta VALUES('garage',lower(hex(randomblob(16))));
CREATE TABLE IF NOT EXISTS operations(
 seq INTEGER PRIMARY KEY AUTOINCREMENT,
 id TEXT NOT NULL UNIQUE CHECK(length(id)>0),
 type TEXT NOT NULL CHECK(length(type)>0),
 entity TEXT NOT NULL CHECK(length(entity)>0),
 parent TEXT NOT NULL DEFAULT '',
 body TEXT NOT NULL CHECK(json_valid(body) AND json_type(body)='object')
);
CREATE INDEX IF NOT EXISTS operation_entity ON operations(type,entity,id);
CREATE INDEX IF NOT EXISTS operation_parent ON operations(type,entity,parent);
CREATE VIEW IF NOT EXISTS leaves AS
 SELECT p.* FROM operations p WHERE NOT EXISTS(
 SELECT 1 FROM operations n WHERE n.type=p.type AND n.entity=p.entity AND n.parent=p.id)
 AND NOT EXISTS(SELECT 1 FROM operations n,json_each(n.body,'$._resolves') r
  WHERE n.type=p.type AND n.entity=p.entity AND r.value=p.id);
CREATE VIEW IF NOT EXISTS current_records AS
 SELECT p.* FROM leaves p
 WHERE p.id=(SELECT max(h.id COLLATE BINARY) FROM leaves h WHERE h.type=p.type AND h.entity=p.entity)
 AND coalesce(json_extract(p.body,'$.deleted'),0)=0;
CREATE VIEW IF NOT EXISTS vehicles AS SELECT entity AS id,body->>'$.name' AS name,body->>'$.year' AS year,
 body->>'$.make' AS make,body->>'$.model' AS model,body->>'$.trim' AS trim,body->>'$.segment' AS segment FROM current_records WHERE type='vehicle';
CREATE VIEW IF NOT EXISTS service_history AS SELECT entity AS id,body->>'$.vehicle' AS vehicle,body->>'$.status' AS status,
 body->>'$.work' AS work,body->>'$.date' AS date,body->>'$.odometer' AS miles,body->>'$.segment' AS segment,
 body->>'$.task' AS task,body->>'$.note' AS note,body->>'$.source' AS source,body FROM current_records WHERE type='service';
CREATE VIEW IF NOT EXISTS specifications AS SELECT entity AS id,body->>'$.vehicle' AS vehicle,body->>'$.category' AS category,
 body->>'$.name' AS name,body->>'$.value' AS value,body->>'$.unit' AS unit,body->>'$.confidence' AS confidence,body->>'$.source' AS source,body FROM current_records WHERE type='spec';
CREATE VIEW IF NOT EXISTS jobs AS SELECT entity AS id,body->>'$.vehicle' AS vehicle,body->>'$.name' AS name,
 body->>'$.status' AS status,body FROM current_records WHERE type='job';
CREATE VIEW IF NOT EXISTS parts AS SELECT entity AS id,body->>'$.name' AS name,body->>'$.number' AS number,body FROM current_records WHERE type='part';
CREATE VIEW IF NOT EXISTS stock_balance AS
 WITH movements AS(
 SELECT body->>'$.part' AS part, CAST(body->>'$.qty' AS REAL) AS qty,1 AS counted FROM current_records WHERE type='stock'
 UNION ALL SELECT p.value->>'$.part',-CAST(p.value->>'$.qty' AS REAL),0 FROM service_history s,json_each(s.body,'$.parts') p WHERE s.status='done')
 SELECT a.id,a.name,CASE WHEN max(m.counted)=1 THEN sum(m.qty) END AS on_hand,
 coalesce(-sum(CASE WHEN m.counted=0 THEN m.qty END),0) AS used FROM parts a LEFT JOIN movements m ON m.part=a.id GROUP BY a.id;
CREATE VIEW IF NOT EXISTS can_captures AS SELECT entity AS id,body->>'$.vehicle' AS vehicle,body->>'$.job' AS job,body->>'$.interface' AS interface,body->>'$.status' AS status,body FROM current_records WHERE type='capture';
CREATE VIEW IF NOT EXISTS can_chunks AS SELECT entity AS id,body->>'$.capture' AS capture,body->>'$.seq' AS chunk_sequence,body FROM current_records WHERE type='chunk';
CREATE VIEW IF NOT EXISTS due_calendar AS
 WITH t AS(SELECT entity AS task,body->>'$.vehicle' AS vehicle,body->>'$.name' AS name,body->>'$.firstDate' AS first_date,body->>'$.baselineDate' AS baseline,CAST(body->>'$.months' AS INT) AS months FROM current_records WHERE type='task'),
 latest AS(SELECT t.*, (SELECT max(s.date) FROM service_history s WHERE s.task=t.task AND s.vehicle=t.vehicle AND s.status='done' AND s.date GLOB '????-??-??') AS last FROM t),
 b AS(SELECT *,coalesce(last,baseline) AS base FROM latest)
 SELECT task,vehicle,name,CASE WHEN last IS NULL AND nullif(first_date,'') IS NOT NULL THEN first_date
 WHEN months>0 AND base GLOB '????-??-??' THEN
 date(base,'start of month',printf('+%d months',months),printf('+%d days',min(CAST(strftime('%d',base) AS INT),CAST(strftime('%d',date(base,'start of month',printf('+%d months',months+1),'-1 day')) AS INT))-1)) END AS due_date FROM b;
CREATE VIEW IF NOT EXISTS vehicle_capture_status AS
 SELECT v.id AS vehicle,CASE WHEN c.id IS NULL THEN 'UNVERIFIED' ELSE 'CONFIRMED' END AS physical_capture,
 c.id AS recording,c.interface FROM vehicles v
 LEFT JOIN current_records n ON n.type='note' AND n.entity='physical-can-'||v.id
 LEFT JOIN can_captures c ON c.id=n.body->>'$.capture' AND c.vehicle=v.id;
CREATE VIEW IF NOT EXISTS maintenance_due AS
 WITH tasks AS (
  SELECT d.*, t.body, (SELECT s.id FROM service_history s WHERE s.vehicle=d.vehicle
   AND s.task=d.task AND s.status='done' AND s.date GLOB '????-??-??'
   ORDER BY s.date DESC, s.miles DESC, s.id DESC LIMIT 1) AS service
  FROM due_calendar d JOIN current_records t ON t.type='task' AND t.entity=d.task),
 readings AS (
  SELECT entity AS id,body->>'$.vehicle' AS vehicle,body->>'$.date' AS day,body->>'$.miles' AS miles,
   coalesce(nullif(body->>'$.segment',''),'original') AS segment,1 AS explicit_reading
   FROM current_records WHERE type='reading' AND json_type(body,'$.miles') IN ('integer','real')
  UNION ALL SELECT id,vehicle,date,miles,coalesce(nullif(segment,''),'original'),0 FROM service_history
   WHERE status='done' AND json_type(body,'$.odometer') IN ('integer','real')),
 basis AS (
  SELECT t.*, s.date AS service_date, s.work AS service_work,
   CASE WHEN s.id IS NOT NULL THEN s.miles ELSE t.body->>'$.baselineMiles' END AS basis_miles,
   coalesce(nullif(CASE WHEN s.id IS NOT NULL THEN s.segment ELSE t.body->>'$.segment' END,''),'original') AS basis_segment,
   coalesce(nullif(v.segment,''),(SELECT r.segment FROM readings r WHERE r.vehicle=t.vehicle AND r.day GLOB '????-??-??'
    ORDER BY r.day DESC,r.explicit_reading DESC,r.miles DESC,r.id DESC LIMIT 1),'original') AS current_segment
  FROM tasks t JOIN vehicles v ON v.id=t.vehicle LEFT JOIN service_history s ON t.service=s.id)
 SELECT b.vehicle,b.task,b.name,b.due_date,b.service,b.service_work,coalesce(b.service_date,b.body->>'$.baselineDate') AS basis_date,
  b.basis_miles,b.basis_segment,b.current_segment,r.id AS reading,r.day AS reading_date,r.miles AS reading_miles,
  CASE WHEN b.service IS NULL AND b.body->>'$.firstMiles' IS NOT NULL THEN b.body->>'$.firstMiles'
   WHEN b.basis_miles IS NOT NULL AND b.body->>'$.miles'>0 THEN b.basis_miles+(b.body->>'$.miles') END AS due_miles
 FROM basis b LEFT JOIN readings r ON r.vehicle=b.vehicle AND r.id=(
  SELECT rr.id FROM readings rr WHERE rr.vehicle=b.vehicle AND rr.segment=b.current_segment AND rr.day GLOB '????-??-??'
  ORDER BY rr.day DESC,rr.explicit_reading DESC,rr.miles DESC,rr.id DESC LIMIT 1)
 WHERE b.service IS NULL OR coalesce(b.body->>'$.months',0)>0 OR coalesce(b.body->>'$.miles',0)>0
 OR (coalesce(b.body->>'$.once',0)=0 AND nullif(b.body->>'$.firstDate','') IS NULL AND b.body->>'$.firstMiles' IS NULL);
PRAGMA user_version=1;
COMMIT;
