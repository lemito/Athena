'use strict';

const el = id => document.getElementById(id);
const labels = {starting: 'Запускается', running: 'Выполняется', stopping: 'Останавливается', completed: 'Завершена', cancelled: 'Остановлена', failed: 'Ошибка', interrupted: 'Прервана'};
const activeStates = new Set(['starting', 'running', 'stopping']);
let tasks = [], selected = '', events = [], cursor = 0, connected = false;
let requestPending = false, pendingSubmission = null, timer = null, refreshing = false;
let listVersion = 0, selectionVersion = 0, retryDelay = 1000;
let renderedList = '';
const fragments = new Map();

function notice(message = '') { el('notice').textContent = message; el('notice').hidden = !message; }
function activeTask() { return tasks.find(task => activeStates.has(task.state)); }
function connection(value) {
  connected = value;
  el('connection-label').textContent = value ? 'Консоль подключена' : 'Нет соединения';
  el('connection-dot').classList.toggle('connected', value);
  controls();
}
async function api(path, body, token) {
  const options = {credentials: 'same-origin', headers: {}};
  if (body !== undefined) {
    options.method = 'POST'; options.headers['Content-Type'] = 'application/json';
    options.body = JSON.stringify(body);
  }
  if (token) options.headers.Authorization = `Bearer ${token}`;
  const response = await fetch('/api/local/' + path, options);
  if (!response.ok) {
    if (response.status === 401) {
      connection(false); el('access-panel').hidden = false; el('welcome').hidden = true;
      el('conversation').hidden = true; el('composer-area').hidden = true; el('running-bar').hidden = true;
      throw new Error('Откройте ссылку доступа из терминала, где запущена консоль.');
    }
    const messages = {400: 'Проверьте каталог проекта, название и размер задания (до 64 КиБ).', 403: 'Доступ разрешён только из локальной консоли.', 409: 'Уже выполняется другая задача или запрос изменился. Обновите список.', 413: 'Задание слишком большое. Максимум — 64 КиБ текста.', 503: 'Локальная история временно недоступна. Повторите попытку.', 507: 'История заполнена (200 задач). Запустите консоль с другим каталогом состояния.'};
    throw new Error(messages[response.status] || `Ошибка запроса (${response.status}).`);
  }
  return response.json();
}
function formatTime(timestamp) {
  return new Date(timestamp * 1000).toLocaleString('ru-RU', {day: '2-digit', month: 'short', hour: '2-digit', minute: '2-digit'});
}
function controls() {
  const active = activeTask(), task = tasks.find(item => item.id === selected);
  const running = task && activeStates.has(task.state);
  el('start-task').disabled = !connected || !!active || requestPending;
  el('prompt').disabled = requestPending;
  el('task-title').disabled = requestPending;
  el('project').readOnly = !!selected || requestPending;
  el('composer-area').hidden = !!selected || !connected;
  el('running-bar').hidden = !running || !connected;
  el('stop-task').disabled = !running || task.state === 'stopping' || requestPending;
  el('running-label').textContent = task?.state === 'stopping' ? 'Останавливаем Codex…' : task?.state === 'starting' ? 'Запускаем Codex…' : 'Codex выполняет задачу';
  el('export-task').disabled = !task || !connected;
}
function renderTasks() {
  const query = el('task-search').value.trim().toLocaleLowerCase();
  const signature = JSON.stringify([query, selected, tasks.map(({id, title, project, state, created_at}) => ({id, title, project, state, created_at}))]);
  if (signature === renderedList) return details();
  renderedList = signature;
  el('task-list').replaceChildren();
  const filtered = tasks.filter(task => `${task.title} ${task.project} ${labels[task.state]}`.toLocaleLowerCase().includes(query));
  for (const task of filtered) {
    const button = document.createElement('button'); button.type = 'button'; button.className = 'task-row';
    button.setAttribute('aria-current', String(task.id === selected));
    const icon = document.createElement('span'); icon.textContent = activeStates.has(task.state) ? '◉' : task.state === 'completed' ? '✓' : task.state === 'failed' ? '!' : '◌'; icon.setAttribute('aria-hidden', 'true');
    const text = document.createElement('span'); text.className = 'task-row-text';
    const title = document.createElement('strong'); title.textContent = task.title;
    const meta = document.createElement('small');
    const status = document.createElement('span'); status.textContent = labels[task.state] || task.state;
    const date = document.createElement('span'); date.textContent = formatTime(task.created_at);
    meta.append(status, date); text.append(title, meta); button.append(icon, text);
    button.addEventListener('click', () => selectTask(task.id).catch(error => notice(error.message)));
    el('task-list').append(button);
  }
  el('task-count').textContent = String(tasks.length);
  el('list-empty').textContent = tasks.length ? 'Ничего не найдено.' : 'Здесь появятся ваши задачи.';
  el('list-empty').hidden = filtered.length > 0;
  details();
}
function details() {
  const task = tasks.find(item => item.id === selected);
  el('task-heading').textContent = task?.title || 'Новая задача';
  el('task-state').textContent = task ? labels[task.state] || task.state : 'Codex';
  el('task-details').hidden = !task;
  if (task) {
    el('project').value = task.project;
    el('detail-state').textContent = labels[task.state] || task.state;
    el('detail-created').textContent = formatTime(task.created_at);
    el('session-id').value = task.session || 'Ожидаем запуск…';
    el('task-error').textContent = task.error ? (task.state === 'interrupted' ? 'Консоль была остановлена. История сохранена. Создайте новую задачу для продолжения.' : 'Не удалось выполнить задачу. Проверьте вход и регистрацию daemon, версию Codex и свободное место в очереди через терминал.') : '';
    el('task-error').hidden = !task.error;
    el('history-caption').textContent = activeStates.has(task.state) ? 'События обновляются автоматически' : 'История выполнения';
  }
  controls();
}
async function selectTask(id) {
  selected = id; ++selectionVersion; events = []; cursor = 0; fragments.clear();
  el('events').replaceChildren(); el('detail-events').textContent = '0';
  el('event-empty').hidden = false; el('conversation').hidden = false; el('welcome').hidden = true;
  el('more-events').hidden = true; renderTasks();
  await loadEvents();
}
function newTask() {
  selected = ''; ++selectionVersion; events = []; cursor = 0; fragments.clear();
  el('conversation').hidden = true; el('welcome').hidden = !connected;
  el('project').value = el('project').dataset.default || '';
  notice(activeTask() ? 'Дождитесь завершения текущей задачи или откройте её и нажмите «Остановить».' : '');
  renderTasks(); el('prompt').focus();
}
function safePayload(value) {
  if (Array.isArray(value)) return value.map(safePayload);
  if (value && typeof value === 'object') return Object.fromEntries(Object.entries(value).filter(([key]) => !['reasoning', 'analysis', 'encrypted_content'].includes(key)).map(([key, item]) => [key, safePayload(item)]));
  return value;
}
function renderEvent(event, target) {
  const payload = event.payload || {}, raw = payload.event || {}, item = raw.item || {};
  if (String(raw.type || '').includes('reasoning') || String(item.type || '').includes('reasoning')) return;
  let label = 'Событие', text = '', kind = event.kind || 'status';
  if (event.kind === 'message') {
    label = payload.role === 'user' ? 'Вы' : 'Codex';
    kind = payload.role === 'user' ? 'user' : 'message';
    text = payload.text ?? item.text ?? '';
  } else if (event.kind === 'usage') {
    label = 'Использование'; const usage = raw.usage || payload.usage || {};
    text = `Вход: ${usage.input_tokens ?? '—'} токенов   ·   Выход: ${usage.output_tokens ?? '—'} токенов`;
  } else if (event.kind === 'tool_call' || event.kind === 'tool_result') {
    kind = 'tool'; label = item.type === 'command_execution' ? 'Команда' : 'Инструмент';
    text = item.command || item.name || item.type || '';
  } else if (event.kind === 'error') {
    label = 'Ошибка'; text = raw.error?.message || raw.message || payload.message || 'Codex сообщил об ошибке.';
  } else {
    label = 'Состояние';
    text = raw.type === 'thread.started' ? 'Сессия Codex запущена.' : payload.provider && payload.sandbox ? 'Codex готов. Режим: только чтение.' : labels[payload.state] || raw.type || 'Обновление состояния';
  }
  const row = target || document.createElement('li'); row.className = 'event ' + kind; row.replaceChildren();
  const heading = document.createElement('div'); heading.className = 'event-heading'; heading.textContent = label;
  const sequence = document.createElement('small'); sequence.textContent = '#' + event.sequence; heading.append(sequence);
  const body = document.createElement('p'); body.className = 'event-body'; body.textContent = typeof text === 'string' ? text : JSON.stringify(safePayload(text));
  row.append(heading, body);
  const output = item.aggregated_output ?? item.output;
  if (output !== undefined) {
    const pre = document.createElement('pre'); pre.textContent = typeof output === 'string' ? output : JSON.stringify(safePayload(output), null, 2); row.append(pre);
  }
  const disclosure = document.createElement('details');
  const summary = document.createElement('summary'); summary.textContent = 'Данные события';
  const pre = document.createElement('pre'); pre.textContent = JSON.stringify(safePayload(payload), null, 2);
  disclosure.append(summary, pre); row.append(disclosure);
  if (!target) el('events').append(row);
}
function appendEvent(event) {
  const payload = event.payload || {};
  if (typeof payload.json_fragment !== 'string') return renderEvent(event);
  if (!Number.isInteger(payload.parts) || payload.parts < 1 || payload.parts > 512 || !Number.isInteger(payload.part) || payload.part < 1 || payload.part > payload.parts || typeof payload.group_id !== 'string') return;
  let group = fragments.get(payload.group_id);
  if (!group) {
    const row = document.createElement('li'); row.className = 'event status';
    el('events').append(row); group = {row, parts: new Map(), count: payload.parts}; fragments.set(payload.group_id, group);
  }
  if (group.count !== payload.parts) return;
  group.parts.set(payload.part, payload.json_fragment);
  group.row.textContent = `Получаем большое событие: ${group.parts.size} из ${group.count} частей`;
  if (group.parts.size === group.count) {
    try {
      const value = JSON.parse(Array.from({length: group.count}, (_, index) => group.parts.get(index + 1)).join(''));
      renderEvent({...event, payload: value}, group.row);
    } catch { group.row.textContent = 'Не удалось собрать событие. Его части доступны в экспорте.'; }
  }
}
async function loadEvents() {
  if (!selected) return;
  const id = selected, after = cursor, version = selectionVersion;
  const page = await api(`tasks/${encodeURIComponent(id)}/events?after=${after}`);
  if (id !== selected || after !== cursor || version !== selectionVersion) return;
  const container = el('conversation');
  const atEnd = container.scrollHeight - container.scrollTop - container.clientHeight < 100;
  for (const event of page.items) { if (event.sequence > cursor) { events.push(event); appendEvent(event); } }
  cursor = page.next_after;
  el('detail-events').textContent = String(events.length);
  el('event-empty').hidden = events.length > 0;
  const task = tasks.find(task => task.id === id);
  el('event-empty').textContent = task && !activeStates.has(task.state) ? 'События не получены. Проверьте параметры запуска в терминале.' : 'Ожидаем первые события от Codex…';
  el('more-events').hidden = page.items.length < 50;
  if (atEnd) container.scrollTop = container.scrollHeight;
}
async function refresh() {
  if (refreshing) return;
  refreshing = true;
  const version = ++listVersion;
  try {
    const page = await api('tasks');
    if (version !== listVersion) return;
    tasks = page.items; connection(true); renderTasks();
    await loadEvents(); retryDelay = 1000;
  } finally { refreshing = false; }
}
function schedule() {
  clearTimeout(timer);
  if (!connected) return;
  timer = setTimeout(async () => {
    if (document.hidden) return schedule();
    try { await refresh(); notice(); }
    catch (error) {
      notice(error.message); retryDelay = Math.min(retryDelay * 2, 30000);
      if (connected) {
        el('connection-label').textContent = 'Восстанавливаем связь…';
        el('connection-dot').classList.remove('connected');
      }
    }
    schedule();
  }, retryDelay);
}
async function connect() {
  try {
    const params = new URLSearchParams(location.hash.slice(1)), token = params.get('token');
    if (token) { history.replaceState(null, '', location.pathname + location.search); await api('connect', {}, token); }
    const config = await api('config');
    el('project-roots').replaceChildren();
    for (const path of config.project_roots) { const item = document.createElement('li'); item.textContent = path; el('project-roots').append(item); }
    el('project').dataset.default = config.project_roots[0];
    if (!selected) el('project').value = config.project_roots[0];
    el('access-panel').hidden = true; connection(true); el('welcome').hidden = !!selected;
    await refresh(); notice(); schedule();
  } catch (error) { connection(false); el('access-panel').hidden = false; el('welcome').hidden = true; notice(error.message); }
}
el('task-form').addEventListener('submit', async event => {
  event.preventDefault();
  if (!connected || requestPending || activeTask()) return;
  const draft = {prompt: el('prompt').value, title: el('task-title').value.trim() || 'Задача Codex', project: el('project').value};
  if (!draft.prompt.trim()) return el('prompt').focus();
  if (!pendingSubmission || ['prompt', 'title', 'project'].some(key => pendingSubmission[key] !== draft[key])) pendingSubmission = {...draft, id: crypto.randomUUID().replaceAll('-', '')};
  requestPending = true; controls(); notice();
  try {
    const task = await api('tasks', pendingSubmission); pendingSubmission = null;
    el('prompt').value = ''; el('task-title').value = '';
    ++listVersion; tasks = [task, ...tasks.filter(item => item.id !== task.id)];
    await selectTask(task.id); schedule();
  } catch (error) { notice(error.message + ' Текст задания сохранён в поле ввода.'); }
  finally { requestPending = false; controls(); }
});
el('stop-task').addEventListener('click', async () => {
  const task = tasks.find(item => item.id === selected);
  if (!task || requestPending || !activeStates.has(task.state)) return;
  requestPending = true; controls();
  try { const updated = await api(`tasks/${task.id}/stop`, {}); tasks = tasks.map(item => item.id === updated.id ? updated : item); renderTasks(); notice(); }
  catch (error) { notice(error.message); }
  finally { requestPending = false; controls(); }
});
el('export-task').addEventListener('click', async () => {
  const task = tasks.find(item => item.id === selected);
  if (!task) return;
  try {
    const history = []; let after = 0;
    while (history.length < 10000) { const page = await api(`tasks/${task.id}/events?after=${after}`); history.push(...page.items.map(safePayload)); if (page.items.length < 50) break; after = page.next_after; }
    const url = URL.createObjectURL(new Blob([JSON.stringify({schema: 1, task, events: history}, null, 2)], {type: 'application/json'}));
    const link = document.createElement('a'); link.href = url; link.download = `athena-task-${task.id}.json`; link.click(); setTimeout(() => URL.revokeObjectURL(url), 1000);
  } catch (error) { notice(error.message); }
});
el('new-task').addEventListener('click', newTask);
el('task-search').addEventListener('input', renderTasks);
el('refresh').addEventListener('click', () => connect());
el('retry-access').addEventListener('click', () => connect());
el('more-events').addEventListener('click', () => loadEvents().catch(error => notice(error.message)));
document.querySelectorAll('[data-prompt]').forEach(button => button.addEventListener('click', () => { el('prompt').value = button.dataset.prompt; el('prompt').focus(); }));
document.addEventListener('keydown', event => {
  if (event.key === 'Enter' && (event.ctrlKey || event.metaKey) && !el('composer-area').hidden) { event.preventDefault(); el('task-form').requestSubmit(); }
  if (event.key.toLowerCase() === 'n' && !event.ctrlKey && !event.metaKey && !event.altKey && !['INPUT', 'TEXTAREA', 'SELECT'].includes(event.target.tagName)) { event.preventDefault(); newTask(); }
});
document.addEventListener('visibilitychange', () => { if (!document.hidden && connected) { refresh().catch(error => notice(error.message)); schedule(); } });
window.addEventListener('pagehide', () => clearTimeout(timer));
controls(); connect();
