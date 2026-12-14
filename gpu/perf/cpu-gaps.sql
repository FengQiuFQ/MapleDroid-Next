-- SPDX-License-Identifier: GPL-3.0-or-later
-- Use the SurfaceFlinger display frame end, not the app's buffer-ready time.
-- Keep layer lifetimes separate and count a display frame once per layer.
WITH panel AS (
  SELECT DISTINCT layer_name, display_frame_token
  FROM actual_frame_timeline_slice
  WHERE (layer_name = 'iDroid panel' OR layer_name GLOB 'iDroid panel#*')
    AND dur > 0 AND display_frame_token > 0 AND present_type NOT LIKE '%Dropped%'
), displays AS (
  SELECT DISTINCT panel.layer_name, f.ts + f.dur AS shown
  FROM panel JOIN actual_frame_timeline_slice f USING (display_frame_token)
  WHERE f.surface_frame_token IS NULL AND f.dur > 0 AND f.present_type NOT LIKE '%Dropped%'
), intervals AS (
  SELECT layer_name, LAG(shown) OVER (PARTITION BY layer_name ORDER BY shown) AS lo, shown AS hi
  FROM displays
), windows AS (
  SELECT * FROM intervals WHERE hi - lo > 16670000 ORDER BY hi - lo DESC LIMIT 20
), spans AS (
  SELECT w.layer_name, w.lo, w.hi, t.utid, t.tid, t.name, s.state,
         MIN(s.ts + s.dur, w.hi) - MAX(s.ts, w.lo) AS ns
  FROM thread_state s JOIN thread t USING (utid)
  JOIN windows w ON s.ts < w.hi AND s.ts + s.dur > w.lo
  WHERE s.dur > 0 AND (t.name IN ('panel-link-out', 'panel-input', 'display-link', 'gpu-service', 'gpu-channel',
        'reims-vgpu.wind', 'SpringBoard', 'backboardd', 'Preferences')
        OR t.name GLOB 'm2v-submit*' OR t.name GLOB 'm2v-complete*')
)
SELECT layer_name, lo AS start_ns, ROUND((hi-lo)/1e6, 3) AS gap_ms, tid, name,
       ROUND(SUM(CASE WHEN state = 'Running' THEN ns ELSE 0 END)/1e6, 3) AS running_ms,
       ROUND(SUM(CASE WHEN state IN ('R', 'R+') THEN ns ELSE 0 END)/1e6, 3) AS ready_ms,
       ROUND(SUM(CASE WHEN state IN ('S', 'D') THEN ns ELSE 0 END)/1e6, 3) AS sleeping_ms,
       ROUND(SUM(ns)/1e6, 3) AS covered_ms,
       ROUND(MAX(CASE WHEN state IN ('R', 'R+') THEN ns ELSE 0 END)/1e6, 3) AS max_ready_slice_ms
FROM spans GROUP BY layer_name, lo, hi, utid, tid, name
ORDER BY gap_ms DESC, start_ns, ready_ms DESC, running_ms DESC;
