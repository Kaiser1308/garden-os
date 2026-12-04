# UI/UX

Modern Industrial IoT, Vietnamese first; responsive light/dark, system fonts and local SVG assets. Primary #183D32, active #22C55E, water #3B82F6, warning #F59E0B, stop #DC2626. Use accessible contrast and explicit text, not color alone. Vanilla HTML/CSS/JS, Fetch, simple state store, no runtime CDN; served via LittleFS. Target asset payload <200 KiB, benchmark.

## Operator (parents)
Large cards per zone; name, status, default duration adjusted within bounds, start/stop, global STOP lock, pause/resume auto. No technical terms. Show countdown from server state, not optimistic timer. If offline/stale, mark unknown and disable remote commands; direct user to physical STOP if needed. One active zone; manual request handling must match queue policy (either show queued or disable other start intentionally, not silently bypass). Physical STOP works without login. Explicit unlock after checks, never automatically resume. Do not show percentage tank or moisture with no sensors.

## Admin
Dashboard: zone/device/automation counts, active task, next schedule, commanded watering duration summary, controller health. Navigation: Dashboard, Zones, Automations, Devices, Tasks, Logs, Diagnostics, Settings. Zone CRUD fields: name, description, icon, valid unassigned valve, enabled, default/max/daily duration, priority. Device CRUD: restricted hardware channel, validated polarity, enable; no arbitrary GPIO. Automation builder WHEN schedule/day, IF supported conditions and immutable safety, THEN zone + duration; enable, edit, delete, run. Task queue: active and pending, cancel/stop. Logs paginated, clear error messages. Settings: time, Wi-Fi, users, limits within hard cap, no ability to disable mandatory safety. Confirm destructive operations and show affected automations; revision conflict asks reload.

## Frontend architecture
`index.html`, `styles/tokens.css`, `layout.css`, `components.css`, `js/app.js`, `router.js`, `api.js`, `store.js`, `components/`, `pages/{operator,dashboard,zones,devices,automations,tasks,logs,diagnostics,settings}.js`, `assets/icons.svg`. This is a plan, not shipped frontend. Poll status ~2s, other health 5–10s, reduce background. No credential logging. Distinguish command accepted, relay commanded, and actual water flow (unverified). Display Vietnamese error messages with stable internal codes.

## Shipped page (2026-12-04, simulation only)
One file, `web/index.html` (about 29 KB), built into the firmware instead of LittleFS: one image to flash, and the page always matches the API. Tabs: Tưới, Lịch, Nhật ký, Cài đặt (admin). Differences from the plan above: no separate files or router; when the connection is lost, start is disabled but stop buttons still try and say clearly when they fail; no diagnostics page beyond one line in Cài đặt; Wi-Fi and accounts stay USB-serial only.
Try it on a computer: `sh simulation/web/run.sh`. Browser test: `simulation/web/ui.test.mjs`.
