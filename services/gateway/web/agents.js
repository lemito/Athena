'use strict';

const el = id => document.getElementById(id);
const labels = {starting: 'Запускается', running: 'Выполняется', stopping: 'Останавливается', completed: 'Завершена', cancelled: 'Остановлена', failed: 'Ошибка', interrupted: 'Прервана'};
const activeStates = new Set(['starting', 'running', 'stopping']);
let tasks = [], selected = '', events = [], cursor = 0, connected = false;
let requestPending = false, pendingSubmission = null, timer = null, refreshing = false;
let listVersion = 0, selectionVersion = 0, retryDelay = 1000;
let renderedList = '';
let profiles = [], activeProfile = '', editingProfile = null, blockedMcp = new Set();
let catalog = {skills: [], mcp: [], instructions: [], warnings: []}, settingsTab = 'agents', catalogVersion = 0;
let profileOptionsKey = '', savingProfile = false;
let catalogLoading = false, catalogProject = '';
const fragments = new Map();
let controlToken = sessionStorage.getItem('athena-control') || '';
const submissionKey = 'athena-pending-submission';
try { pendingSubmission = JSON.parse(sessionStorage.getItem(submissionKey)); } catch {}
function rememberSubmission(value) {
  // Persist before sending: a reload after a lost response must reuse the ID.
  if (value) sessionStorage.setItem(submissionKey, JSON.stringify(value));
  else sessionStorage.removeItem(submissionKey);
  pendingSubmission = value;
}

function notice(message = '') { el('notice').textContent = message; el('notice').hidden = !message; }
function activeTask() { return tasks.find(task => activeStates.has(task.state)); }
function connection(value) {
  connected = value;
  el('connection-label').textContent = value ? 'Консоль подключена' : 'Нет соединения';
  el('connection-dot').classList.toggle('connected', value);
  controls();
}
async function api(path, body, token) {
  const options = {credentials: 'omit', headers: {}};
  if (body !== undefined) {
    options.method = 'POST'; options.headers['Content-Type'] = 'application/json';
    options.body = JSON.stringify(body);
  }
  if (token || controlToken) options.headers.Authorization = `Bearer ${token || controlToken}`;
  const response = await fetch('/api/local/' + path, options);
  if (!response.ok) {
    if (response.status === 401) {
      connection(false); el('access-panel').hidden = false; el('welcome').hidden = true;
      el('conversation').hidden = true; el('composer-area').hidden = true; el('running-bar').hidden = true;
      throw new Error('Откройте ссылку доступа из терминала, где запущена консоль.');
    }
    const messages = {400: path.startsWith('profiles') ? 'Проверьте название профиля и имя модели.' : 'Проверьте каталог проекта, название и размер задания (до 64 КиБ).', 403: 'Доступ разрешён только из локальной консоли.', 409: path.startsWith('profiles') ? 'Профиль изменился. Закройте и снова откройте настройки перед сохранением.' : 'Проверьте профиль, MCP и наличие другой задачи. Обновите список.', 413: 'Задание слишком большое. Максимум — 64 КиБ текста.', 503: 'Локальная история временно недоступна. Повторите попытку.', 507: path.startsWith('profiles') ? 'Достигнут лимит: 30 профилей.' : 'История заполнена (200 задач). Запустите консоль с другим каталогом состояния.'};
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
  el('start-task').disabled = !connected || !!active || requestPending || !profiles.length;
  el('prompt').disabled = requestPending;
  el('task-title').disabled = requestPending;
  el('project').readOnly = !!selected || requestPending;
  el('composer-area').hidden = !!selected || !connected;
  el('running-bar').hidden = !running || !connected;
  el('stop-task').disabled = !running || task.state === 'stopping' || requestPending;
  el('running-label').textContent = task?.state === 'stopping' ? 'Останавливаем Codex…' : task?.state === 'starting' ? 'Запускаем Codex…' : 'Codex выполняет задачу';
  el('export-task').disabled = !task || !connected;
  renderProfileSummary();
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
function sourceLabel(scope) {
  return ({user: 'Пользователь', project: 'Проект', system: 'Система', legacy: 'Codex Home'})[scope] || scope;
}
function sourceLine(list, text) {
  const item = document.createElement('li');
  item.textContent = text;
  list.append(item);
}
el('task-configuration').addEventListener('toggle', async () => {
  if (!selected || !el('task-configuration').open) return;
  const version = selectionVersion, list = el('configuration-list');
  list.replaceChildren();
  sourceLine(list, 'Загрузка…');
  try {
    const {snapshot} = await api(`tasks/${selected}/configuration`);
    if (version !== selectionVersion) return;
    list.replaceChildren();
    if (!snapshot) return sourceLine(list, 'Для этой задачи снимок не сохранён.');
    const {adapter} = snapshot;
    sourceLine(list, `Codex CLI ${adapter.required_version} · ${adapter.transport} · ${adapter.sandbox}`);
    const capabilities = [['start', 'Запуск'], ['cancel', 'Остановка'], ['resume', 'Продолжение'],
      ['interactive_input', 'Интерактивный ввод'], ['subagents', 'Субагенты']];
    sourceLine(list, capabilities.map(([key, label]) => `${label} — ${adapter[key] ? 'да' : 'нет'}`).join(' · '));
    sourceLine(list, snapshot.model_source === 'profile' ? 'Модель задана профилем Athena' : 'Модель выбирает Codex');
    for (const file of [...snapshot.config_sources, ...snapshot.instructions]) {
      sourceLine(list, `${sourceLabel(file.scope)} · ${file.path}`);
    }
    for (const skill of snapshot.skills) {
      sourceLine(list, `$${skill.name} · ${skill.invocable ? 'упомянут в задании' : 'только просмотр'} · ${skill.path}`);
    }
    for (const server of snapshot.mcp) {
      const state = server.blocked_by_profile ? 'заблокирован профилем' :
        server.configured_enabled ? 'включён в файле' : 'отключён в файле';
      sourceLine(list, `MCP ${server.name} · ${state} · ${server.transport} · ${server.source}`);
    }
    for (const warning of snapshot.warnings) sourceLine(list, `Не удалось прочитать ${warning.source}`);
  } catch (error) {
    if (version === selectionVersion) { list.replaceChildren(); sourceLine(list, error.message); }
  }
});
function downloadJson(filename, data) {
  const url = URL.createObjectURL(new Blob([JSON.stringify(data, null, 2)], {type: 'application/json'}));
  const link = document.createElement('a');
  link.href = url; link.download = filename; link.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

let diagnostics = null;
function resetDiagnostics() {
  diagnostics = null;
  el('task-diagnostics').open = false;
  el('diagnostics-list').replaceChildren();
  el('export-diagnostics').disabled = true;
  el('refresh-diagnostics').disabled = false;
}
async function loadDiagnostics() {
  const refresh = el('refresh-diagnostics');
  if (!selected || refresh.disabled || !el('task-diagnostics').open) return;
  const version = selectionVersion, list = el('diagnostics-list');
  diagnostics = null;
  refresh.disabled = el('export-diagnostics').disabled = true;
  list.replaceChildren();
  sourceLine(list, 'Загрузка…');
  try {
    const data = await api(`tasks/${selected}/diagnostics`);
    if (version !== selectionVersion) return;
    list.replaceChildren();
    const missing = 'нет данных';
    const ms = value => value == null ? missing : `${value} мс`;
    const {delivery, console: stats} = data;
    const rate = stats.failure_rate == null ? missing : `${(100 * stats.failure_rate).toFixed(1)}%`;
    sourceLine(list, `ID задачи и запроса · ${data.task_id}`);
    sourceLine(list, `Сессия · ${data.session_id || missing} · Попытка ${data.attempt ?? missing}`);
    sourceLine(list, `В очереди · ${ms(data.queue_ms)} · Выполнение · ${ms(data.runtime_ms)}`);
    sourceLine(list, `Событий · ${data.event_count}`);
    sourceLine(list, delivery
      ? `Подтверждено · ${delivery.acknowledged} · Ожидают · ${delivery.pending} · Максимальная задержка · ${ms(delivery.max_ack_ms)}`
      : 'Доставка · нет данных');
    sourceLine(list, `Входные токены · ${data.input_tokens ?? missing} · Выходные · ${data.output_tokens ?? missing}`);
    sourceLine(list, `В консоли · активных исполнителей ${stats.active_workers} · доля ошибок ${rate}`);
    diagnostics = data;
    el('export-diagnostics').disabled = false;
  } catch {
    list.replaceChildren();
    sourceLine(list, 'Не удалось загрузить отчёт. Обновите данные.');
  } finally {
    if (version === selectionVersion) refresh.disabled = false;
  }
}
el('task-diagnostics').addEventListener('toggle', loadDiagnostics);
el('refresh-diagnostics').addEventListener('click', loadDiagnostics);
el('export-diagnostics').addEventListener('click', () => {
  if (diagnostics) downloadJson(`athena-diagnostics-${selected}.json`, diagnostics);
});

async function selectTask(id) {
  resetDiagnostics();
  el('task-configuration').open = false;
  el('configuration-list').replaceChildren();
  selected = id; ++selectionVersion; events = []; cursor = 0; fragments.clear();
  el('events').replaceChildren(); el('detail-events').textContent = '0';
  el('event-empty').hidden = false; el('conversation').hidden = false; el('welcome').hidden = true;
  el('more-events').hidden = true; renderTasks();
  await loadEvents();
}
function newTask() {
  resetDiagnostics();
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
    if (item.type === 'mcp_tool_call') {
      const failed = item.error || item.status === 'failed' || item.result?.isError;
      label = event.kind === 'tool_call' ? 'Вызов MCP' : failed ? 'Ошибка MCP' : 'Ответ MCP';
      text = [item.server, item.tool].filter(Boolean).join(' · ') || 'MCP';
    }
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
    tasks = page.items;
    if (pendingSubmission && tasks.some(task => task.id === pendingSubmission.id)) {
      const id = pendingSubmission.id;
      el('prompt').value = ''; el('task-title').value = '';
      rememberSubmission(null);
      await selectTask(id);
    }
    connection(true); renderTasks();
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
    if (token) {
      history.replaceState(null, '', location.pathname + location.search);
      await api('connect', {}, token);
      controlToken = token; sessionStorage.setItem('athena-control', token);
    }
    const config = await api('config');
    el('project-roots').replaceChildren();
    for (const path of config.project_roots) { const item = document.createElement('li'); item.textContent = path; el('project-roots').append(item); }
    el('project').dataset.default = config.project_roots[0];
    if (!selected) el('project').value = config.project_roots[0];
    if (pendingSubmission && !selected) {
      el('prompt').value = pendingSubmission.prompt;
      el('task-title').value = pendingSubmission.title;
      el('project').value = pendingSubmission.project;
      activeProfile = pendingSubmission.profile_id;
    }
    await loadProfiles();
    el('access-panel').hidden = true; connection(true); el('welcome').hidden = !!selected;
    await refresh(); notice(); schedule();
  } catch (error) { connection(false); el('access-panel').hidden = false; el('welcome').hidden = true; notice(error.message); }
}
el('task-form').addEventListener('submit', async event => {
  event.preventDefault();
  if (!connected || requestPending || activeTask()) return;
  const profile = profiles.find(row => row.id === activeProfile);
  if (!profile) return notice('Выберите профиль агента.');
  const draft = {prompt: el('prompt').value, title: el('task-title').value.trim() || 'Задача Codex', project: el('project').value,
    profile_id: profile.id, profile_version: profile.version};
  if (!draft.prompt.trim()) return el('prompt').focus();
  if (!pendingSubmission || ['prompt', 'title', 'project', 'profile_id', 'profile_version'].some(key => pendingSubmission[key] !== draft[key])) rememberSubmission({...draft, id: crypto.randomUUID().replaceAll('-', '')});
  requestPending = true; controls(); notice();
  try {
    const task = await api('tasks', pendingSubmission); rememberSubmission(null);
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
    downloadJson(`athena-task-${task.id}.json`, {schema: 1, task, events: history});
  } catch (error) { notice(error.message); }
});
el('new-task').addEventListener('click', newTask);
el('task-search').addEventListener('input', renderTasks);
el('refresh').addEventListener('click', () => connect());
el('retry-access').addEventListener('click', () => connect());
el('more-events').addEventListener('click', () => loadEvents().catch(error => notice(error.message)));
document.querySelectorAll('[data-prompt]').forEach(button => button.addEventListener('click', () => { el('prompt').value = button.dataset.prompt; el('prompt').focus(); }));
document.addEventListener('keydown', event => {
  if (el('agent-settings').open) return;
  if (event.key === 'Enter' && (event.ctrlKey || event.metaKey) && !el('composer-area').hidden) { event.preventDefault(); el('task-form').requestSubmit(); }
  if (event.key.toLowerCase() === 'n' && !event.ctrlKey && !event.metaKey && !event.altKey && !['INPUT', 'TEXTAREA', 'SELECT'].includes(event.target.tagName)) { event.preventDefault(); newTask(); }
});
document.addEventListener('visibilitychange', () => { if (!document.hidden && connected) { refresh().catch(error => notice(error.message)); schedule(); } });
window.addEventListener('pagehide', () => clearTimeout(timer));

async function loadProfiles() {
  profiles = (await api('profiles')).items;
  if (!profiles.some(row => row.id === activeProfile)) activeProfile = profiles[0]?.id || '';
  renderProfileSummary();
}
function renderProfileSummary() {
  const task = tasks.find(row => row.id === selected);
  const snapshot = task ? (task.run_profile && Object.keys(task.run_profile).length ? task.run_profile : {legacy: true, name: 'Codex · старый запуск'}) : null;
  const profile = snapshot || profiles.find(row => row.id === activeProfile);
  const key = JSON.stringify([profiles, snapshot]);
  if (key !== profileOptionsKey) {
    profileOptionsKey = key; el('agent-profile').replaceChildren();
    for (const row of profiles) { const option = document.createElement('option'); option.value = row.id; option.textContent = row.name; el('agent-profile').append(option); }
    if (snapshot) { const option = document.createElement('option'); option.value = 'history'; option.textContent = snapshot.legacy ? snapshot.name : `${snapshot.name} · v${snapshot.version}`; el('agent-profile').append(option); }
  }
  el('agent-profile').value = snapshot ? 'history' : activeProfile;
  el('agent-profile').disabled = !!selected || requestPending || !connected;
  el('configure-profile').disabled = !connected;
  el('profile-summary-name').textContent = profile?.name || 'Codex CLI';
  el('profile-model').textContent = snapshot?.legacy ? 'Не зафиксирована' : profile?.model || 'По настройкам Codex';
  el('profile-mcp-count').textContent = snapshot?.legacy ? 'Не зафиксировано' : String(profile?.disabled_mcp?.length || 0);
}
function settingsNotice(message = '') { el('settings-notice').textContent = message; el('settings-notice').hidden = !message; }
function settingsPanel(tab) {
  settingsTab = tab;
  for (const name of ['agents', 'skills', 'mcp']) el('settings-' + name).hidden = name !== tab;
  document.querySelectorAll('[data-settings-tab]').forEach(button => button.setAttribute('aria-pressed', String(button.dataset.settingsTab === tab)));
  el('save-profile').hidden = tab === 'skills';
}
function editProfile(profile) {
  editingProfile = profile || null;
  blockedMcp = new Set(profile?.disabled_mcp || []);
  el('profile-name').value = profile?.name || '';
  el('profile-model-input').value = profile?.model || '';
  el('profile-version').textContent = profile ? `Версия ${profile.version}` : 'Новый профиль';
  el('settings-profile').value = profile?.id || 'new';
  el('delete-profile').disabled = !profile || profile.id === '0'.repeat(32) || savingProfile;
  settingsNotice(); renderCatalog();
}
function profileChoices() {
  el('settings-profile').replaceChildren();
  for (const profile of profiles) { const option = document.createElement('option'); option.value = profile.id; option.textContent = profile.name; el('settings-profile').append(option); }
  const option = document.createElement('option'); option.value = 'new'; option.textContent = 'Новый профиль'; el('settings-profile').append(option);
}
async function refreshCatalog() {
  const version = ++catalogVersion;
  const project = el('project').value;
  if (project !== catalogProject) catalog = {skills: [], mcp: [], instructions: [], warnings: []};
  catalogLoading = true; renderCatalog();
  el('refresh-catalog').disabled = true;
  try {
    const result = await api('catalog?project=' + encodeURIComponent(project));
    if (version !== catalogVersion) return;
    catalog = result; catalogProject = project; renderCatalog();
    settingsNotice(result.warnings.length ? 'Часть конфигурации не удалось прочитать. Проверьте файлы настроек Codex.' : '');
  } catch (error) { if (version === catalogVersion) settingsNotice(error.message); }
  finally { if (version === catalogVersion) { catalogLoading = false; el('refresh-catalog').disabled = false; renderCatalog(); } }
}
async function openSettings(tab = 'agents') {
  if (!connected) return notice('Сначала подключитесь к локальной консоли.');
  try { await loadProfiles(); } catch (error) { return notice(error.message); }
  profileChoices(); editProfile(profiles.find(row => row.id === activeProfile)); settingsPanel(tab);
  if (!el('agent-settings').open) el('agent-settings').showModal();
  await refreshCatalog();
}
function catalogRow(name, description, source) {
  const row = document.createElement('article'); row.className = 'catalog-row';
  const body = document.createElement('div'); body.className = 'catalog-body';
  const title = document.createElement('h3'); title.textContent = name;
  const detail = document.createElement('p'); detail.textContent = description;
  const path = document.createElement('small'); path.textContent = source;
  body.append(title, detail, path); row.append(body); return row;
}
function renderCatalog() {
  el('skills-count').textContent = String(catalog.skills.length); el('mcp-count').textContent = String(catalog.mcp.length);
  const files = el('config-files');
  files.replaceChildren();
  for (const file of catalog.config_sources || []) sourceLine(files, `${sourceLabel(file.scope)} · ${file.path}`);
  if (!files.children.length && !catalogLoading) sourceLine(files, 'Файлы config.toml не найдены.');
  el('instruction-files').replaceChildren();
  for (const instruction of catalog.instructions) { const item = document.createElement('li'); item.textContent = instruction.path; el('instruction-files').append(item); }
  if (!catalog.instructions.length) { const item = document.createElement('li'); item.textContent = 'В разрешённых каталогах файлы инструкций не найдены.'; el('instruction-files').append(item); }
  const query = el('skill-search').value.trim().toLocaleLowerCase();
  el('skill-catalog').replaceChildren();
  for (const skill of catalog.skills.filter(row => `${row.name} ${row.description}`.toLocaleLowerCase().includes(query))) {
    const row = catalogRow(skill.name, skill.description, skill.path);
    const button = document.createElement('button'); button.type = 'button'; button.className = 'secondary';
    button.textContent = skill.invocable ? `Вставить $${skill.name}` : 'Только просмотр'; button.disabled = !skill.invocable || requestPending || catalogLoading;
    button.addEventListener('click', () => { const project = catalogProject; newTask(); el('project').value = project; const mention = '$' + skill.name; if (!el('prompt').value.includes(mention)) el('prompt').value = mention + '\n\n' + el('prompt').value; el('agent-settings').close(); el('prompt').focus(); });
    row.append(button); el('skill-catalog').append(row);
  }
  if (!el('skill-catalog').children.length) { const empty = document.createElement('p'); empty.className = 'settings-help'; empty.textContent = query ? 'Подходящих skills нет.' : 'Локальные skills не найдены.'; el('skill-catalog').append(empty); }
  el('mcp-catalog').replaceChildren();
  const known = new Set(catalog.mcp.map(row => row.name));
  const entries = [...catalog.mcp, ...Array.from(blockedMcp).filter(name => !known.has(name)).map(name => ({name, controllable: true, source: 'Не найден в текущем проекте', transport: 'unknown', configured_enabled: false}))];
  for (const server of entries) {
    const row = catalogRow(server.name, `${server.transport} · ${server.configured_enabled ? 'Включён в конфигурации' : 'Отключён в конфигурации'} · соединение не проверялось`, server.source);
    const label = document.createElement('label'); label.className = 'mcp-toggle';
    const checkbox = document.createElement('input'); checkbox.type = 'checkbox'; checkbox.checked = blockedMcp.has(server.name); checkbox.disabled = !server.controllable || savingProfile || catalogLoading;
    checkbox.setAttribute('aria-label', `Блокировать MCP ${server.name}`);
    checkbox.addEventListener('change', () => { if (checkbox.checked) blockedMcp.add(server.name); else blockedMcp.delete(server.name); });
    label.append(checkbox, document.createTextNode(server.controllable ? 'Блокировать' : 'Только просмотр')); row.append(label); el('mcp-catalog').append(row);
  }
  if (!entries.length) { const empty = document.createElement('p'); empty.className = 'settings-help'; empty.textContent = 'MCP-серверы в локальной конфигурации не найдены.'; el('mcp-catalog').append(empty); }
}
el('agent-profile').addEventListener('change', () => { activeProfile = el('agent-profile').value; renderProfileSummary(); });
el('configure-profile').addEventListener('click', () => openSettings());
document.querySelectorAll('[data-settings]').forEach(button => button.addEventListener('click', () => openSettings(button.dataset.settings)));
document.querySelectorAll('[data-settings-tab]').forEach(button => button.addEventListener('click', () => settingsPanel(button.dataset.settingsTab)));
el('close-settings').addEventListener('click', () => el('agent-settings').close());
el('settings-profile').addEventListener('change', () => editProfile(profiles.find(row => row.id === el('settings-profile').value)));
el('new-profile').addEventListener('click', () => { editProfile(null); settingsPanel('agents'); el('profile-name').focus(); });
el('skill-search').addEventListener('input', renderCatalog);
el('refresh-catalog').addEventListener('click', refreshCatalog);
el('profile-form').addEventListener('submit', async event => {
  event.preventDefault(); if (savingProfile || settingsTab === 'skills') return;
  const name = el('profile-name').value.trim();
  if (!name) { settingsPanel('agents'); el('profile-name').focus(); return settingsNotice('Введите название профиля.'); }
  const body = {name, model: el('profile-model-input').value.trim(), disabled_mcp: Array.from(blockedMcp)};
  if (editingProfile) { body.id = editingProfile.id; body.version = editingProfile.version; }
  savingProfile = true; el('save-profile').disabled = true;
  el('delete-profile').disabled = true;
  for (const id of ['profile-name', 'profile-model-input', 'settings-profile', 'new-profile']) el(id).disabled = true;
  renderCatalog();
  try {
    const profile = await api('profiles', body); activeProfile = profile.id;
    await loadProfiles(); profileChoices(); editProfile(profile); settingsNotice('Профиль сохранён. Настройки применятся к новым задачам.');
  } catch (error) { settingsNotice(error.message + ' Изменения оставлены в форме.'); }
  finally {
    savingProfile = false; el('save-profile').disabled = false;
    for (const id of ['profile-name', 'profile-model-input', 'settings-profile', 'new-profile']) el(id).disabled = false;
    el('delete-profile').disabled = !editingProfile || editingProfile.id === '0'.repeat(32);
    renderCatalog();
  }
});
el('delete-profile').addEventListener('click', async () => {
  if (!editingProfile || savingProfile || editingProfile.id === '0'.repeat(32)) return;
  if (!window.confirm(`Удалить профиль «${editingProfile.name}»? История задач сохранится.`)) return;
  const profile = editingProfile;
  savingProfile = true; el('delete-profile').disabled = true; el('save-profile').disabled = true;
  for (const id of ['profile-name', 'profile-model-input', 'settings-profile', 'new-profile']) el(id).disabled = true;
  renderCatalog();
  try {
    await api(`profiles/${profile.id}/delete`, {version: profile.version});
    await loadProfiles(); profileChoices(); editProfile(profiles.find(row => row.id === activeProfile));
    settingsNotice('Профиль удалён. История задач сохранена.');
  } catch (error) { settingsNotice(error.message); }
  finally {
    savingProfile = false; el('save-profile').disabled = false;
    for (const id of ['profile-name', 'profile-model-input', 'settings-profile', 'new-profile']) el(id).disabled = false;
    el('delete-profile').disabled = !editingProfile || editingProfile.id === '0'.repeat(32);
    renderCatalog();
  }
});
controls(); connect();
