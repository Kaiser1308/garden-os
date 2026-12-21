// Browser test of web/index.html against the firmware code on this computer (simulation only, not a hardware test).
// Build first: sh simulation/web/run.sh (Ctrl+C). Run: PLAYWRIGHT=/path/to/playwright-core/index.mjs node simulation/web/ui.test.mjs [screenshot-dir]
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
const { chromium } = await import(process.env.PLAYWRIGHT || 'playwright');
const shots = process.argv[2], port = 8091, url = 'http://127.0.0.1:' + port + '/';
let server;
const boot = async () => {
  server = spawn('simulation/out/web-server', [String(port)], { stdio: ['ignore', 'pipe', 'inherit'] });
  await new Promise((ok, no) => { server.stdout.once('data', ok); server.once('exit', () => no(new Error('server did not start'))); });
};
const kill = () => new Promise((ok) => { server.once('exit', ok); server.kill('SIGKILL'); });
await boot();
const browser = await chromium.launch(process.env.CHROMIUM ? { executablePath: process.env.CHROMIUM } : {});
const errors = [];
const open = async (user, opt = {}) => {
  const p = await (await browser.newContext({ viewport: { width: 390, height: 844 }, ...opt })).newPage();
  p.setDefaultTimeout(8000);
  p.on('pageerror', (e) => errors.push(String(e))); p.on('console', (m) => m.type() === 'error' && !/Failed to load resource/.test(m.text()) && errors.push(m.text()));
  await p.goto(url); await p.getByLabel('Tên đăng nhập').fill(user); await p.getByLabel('Mật khẩu').fill('vuon-demo'); await p.getByRole('button', { name: 'Đăng nhập' }).click();
  await p.getByRole('button', { name: 'Dừng tất cả và khóa' }).waitFor(); return p;
};
const shot = async (p, n) => { if (shots) await p.screenshot({ path: shots + '/' + n + '.png' }); };
const btn = (p, name, exact = true) => p.getByRole('button', { name, exact });
const card = (p, name) => p.locator('.zone', { hasText: name });
const pass = (n) => console.log('PASS ' + n);
try {
  const a = await open('admin');
  assert.ok(await card(a, 'Sầu riêng').locator('button.go').isDisabled()); await shot(a, '1-locked');
  await btn(a, 'Mở khóa').click();
  await card(a, 'Sầu riêng').getByRole('button', { name: 'Thêm thời gian' }).click();
  await card(a, 'Sầu riêng').getByRole('button', { name: 'Tưới 35 giây' }).click();
  await card(a, 'Sầu riêng').getByText(/Đã ra lệnh mở van, còn 3\d giây/).waitFor();
  await card(a, 'Vườn rau').locator('button.go').click(); await card(a, 'Vườn rau').getByText('Đang chờ tới lượt').waitFor(); await shot(a, '2-running');
  await card(a, 'Vườn rau').getByRole('button', { name: 'Dừng' }).click(); await card(a, 'Vườn rau').getByText('Không tưới').waitFor();
  await card(a, 'Sầu riêng').getByRole('button', { name: 'Dừng' }).click(); await card(a, 'Sầu riêng').getByText('Không tưới').waitFor();
  pass('unlock, start, queue and stop from the page');

  await btn(a, 'Cài đặt').click(); await shot(a, '3-settings');
  await a.locator('.row', { hasText: 'Vườn rau' }).getByRole('button', { name: 'Sửa' }).click();
  await a.getByLabel('Tên', { exact: true }).fill('Rau <b>sạch</b>'); await a.getByLabel('Mỗi lần tưới (giây)').fill('45'); await shot(a, '4-zone-form'); await btn(a, 'Lưu').click();
  await a.getByRole('heading', { name: 'Rau <b>sạch</b>' }).waitFor(); await a.getByText('Mỗi lần 45 giây').waitFor();
  pass('zone edited; names are shown as text, never as HTML');

  await btn(a, 'Lịch').click(); await btn(a, 'Thêm lịch').click();
  await a.getByLabel('Giờ tưới').fill('05:30'); await a.getByText('CN', { exact: true }).click(); await a.getByLabel('Tưới trong bao lâu (giây)').fill('20'); await shot(a, '5-schedule-form'); await btn(a, 'Lưu').click();
  await a.getByText('T2, T3, T4, T5, T6, T7, 20 giây').waitFor();
  await btn(a, 'Sửa').click();
  const b = await open('admin', { viewport: { width: 1200, height: 800 }, colorScheme: 'dark' }); // second admin edits first
  await btn(b, 'Lịch').click(); await btn(b, 'Sửa').click(); await b.getByLabel('Giờ tưới').fill('05:31'); await btn(b, 'Lưu').click(); await b.getByText('05:31').waitFor(); await shot(b, '6-desktop-dark');
  await a.getByLabel('Giờ tưới').fill('09:00'); await btn(a, 'Lưu').click(); await a.getByText('Có người vừa thay đổi').waitFor(); await btn(a, 'Hủy').click(); await a.getByText('05:31').waitFor();
  pass('schedule added and edited; a stale edit is refused');

  // Let the schedule fire by itself: set the simulated clock to 10 s before it.
  await btn(a, 'Dừng tất cả và khóa').click(); await btn(a, 'Mở khóa').waitFor();
  const tok = await a.evaluate(() => localStorage.getItem('token'));
  const call = async (m, path, body) => (await fetch(url + 'api/v1' + path, { method: m, headers: { Authorization: 'Bearer ' + tok, 'Content-Type': 'application/json' }, body: body && JSON.stringify(body) })).status;
  const monday = new Date(Date.now() + 864e5); while (monday.getUTCDay() !== 1) monday.setTime(+monday + 864e5);
  assert.equal(await call('POST', '/system/time', { time: monday.toISOString().slice(0, 10) + ' 05:30:50' }), 200);
  await btn(a, 'Mở khóa').click(); await btn(a, 'Tưới').click();
  await card(a, 'Sầu riêng').getByText(/Đã ra lệnh mở van/).waitFor({ timeout: 20000 }); await btn(a, 'Dừng tất cả và khóa').click(); await card(a, 'Sầu riêng').getByText('Không tưới').waitFor();
  await btn(a, 'Nhật ký').click(); await a.getByText('Dừng giữa chừng: Sầu riêng').first().waitFor(); await shot(a, '7-log');
  pass('a schedule waters at its time; global stop closes and locks');

  const o = await open('bame'); assert.equal(await btn(o, 'Cài đặt').count(), 0); assert.equal(await btn(o, 'Mở khóa').count(), 0);
  for (const t of ['Tưới', 'Lịch', 'Nhật ký']) { await btn(o, t).click(); assert.ok(await o.evaluate(() => document.documentElement.scrollWidth <= innerWidth), t + ' scrolls sideways'); }
  assert.equal(await btn(o, 'Thêm lịch').count(), 0);
  pass('operator sees no settings; phone layout does not scroll sideways');

  await btn(a, 'Tưới').click(); await btn(a, 'Mở khóa').click(); await card(a, 'Sầu riêng').locator('button.go').click(); await card(a, 'Sầu riêng').getByText(/Đã ra lệnh mở van/).waitFor();
  await kill(); await a.getByText('Mất kết nối').waitFor({ timeout: 15000 }); assert.equal(await card(a, 'Sầu riêng').locator('.state').textContent(), 'Không rõ'); await shot(a, '8-offline');
  await btn(a, 'Dừng tất cả và khóa').click(); await a.getByText('CHƯA DỪNG ĐƯỢC').waitFor();
  await boot(); await a.getByLabel('Tên đăng nhập').waitFor({ timeout: 15000 }); // sessions do not survive a reboot
  const c = await open('admin'); await card(c, 'Sầu riêng').getByText('Không tưới').waitFor(); await btn(c, 'Mở khóa').waitFor();
  pass('lost connection is shown, a failed stop says so, and nothing restarts after a reboot');
  await btn(c, 'Mở khóa').click();
  await card(c, 'Sầu riêng').locator('button.go').click();
  await card(c, 'Sầu riêng').getByText(/Đã ra lệnh mở van/).waitFor();
  // Hold a real running snapshot until the STOP refresh has painted the locked state.
  const release = Promise.withResolvers();
  const held = Promise.withResolvers();
  await c.route('**/system/status', async route => {
    const response = await route.fetch();
    held.resolve();
    await release.promise;
    await route.fulfill({ response });
  }, { times: 1 });
  const oldPoll = c.evaluate(() => poll());
  await Promise.race([held.promise, new Promise((_, reject) => setTimeout(() => reject(Error('missing snapshot')), 5000).unref())]);
  await btn(c, 'Dừng tất cả và khóa').click();
  await btn(c, 'Mở khóa').waitFor({ timeout: 4000 });
  release.resolve();
  await oldPoll;
  assert.equal(await card(c, 'Sầu riêng').locator('.state').textContent(), 'Không tưới');
  assert.ok(await card(c, 'Sầu riêng').locator('button.go').isDisabled());
  pass('a late running snapshot cannot overwrite STOP');

  await btn(c, 'Lịch').click(); await btn(c, 'Thêm lịch').click(); await btn(c, 'Lưu').click();
  await btn(c, 'Sửa').click();
  const d = await open('admin');
  await btn(d, 'Cài đặt').click();
  await d.locator('.row', { hasText: 'Sầu riêng' }).getByRole('button', { name: 'Sửa' }).click();
  d.once('dialog', dialog => dialog.accept());
  await btn(d, 'Xóa').click();
  await c.getByText('Khu vực đã bị xóa', { exact: false }).waitFor();
  assert.ok(await btn(c, 'Lưu').isDisabled());
  assert.ok(await btn(c, 'Xóa').isDisabled());
  await btn(c, 'Hủy').click();
  await c.getByText('Chưa có lịch nào.').waitFor();
  pass('deleting a zone invalidates the open schedule editor without retargeting');
  assert.deepEqual(errors, []); pass('no script errors');
} catch (e) { // what each page looked like, then fail
  let i = 0; for (const x of browser.contexts()) for (const p of x.pages()) await shot(p, 'fail-' + ++i).catch(() => {});
  console.log('script errors:', errors); throw e;
} finally { await browser.close(); server.kill('SIGKILL'); }
