'use strict';

const $ = (id) => document.getElementById(id);
let accessToken = '';
let nextCursor;
let refreshRequest;
let accountMode = 'login';

const errors = {
  400: 'Check the values you entered.',
  401: 'Sign in again to continue.',
  403: 'This action is unavailable.',
  404: 'This link is no longer available.',
  409: 'An account already uses this email.',
  429: 'The request limit was reached. Try again later.',
  503: 'Athena is temporarily unavailable.',
};

function jsonRequest(path, body) {
  const send = () => fetch(path, {
    method: 'POST',
    headers: {'Content-Type': 'application/json'},
    body: JSON.stringify(body),
    credentials: 'same-origin',
  });
  // Refresh cookies are shared by tabs and rotate after each successful request.
  // Serialize all session writes so login/logout cannot race a refresh either.
  return navigator.locks ? navigator.locks.request('athena-session', send) : send();
}

function setAccount(signedIn) {
  $('account').hidden = signedIn;
  $('links').hidden = !signedIn;
  $('notes').hidden = !signedIn;
  $('logout').hidden = !signedIn;
  if (signedIn) loadNotes().catch(() => { $('note-state').textContent = 'Notes unavailable. Try Find notes again.'; });
  if (!signedIn) {
    accessToken = '';
    showNote(null);
    $('note-list').replaceChildren();
    $('link-list').replaceChildren();
    $('analytics').hidden = true;
    $('analytics-days').replaceChildren();
    $('analytics-summary').textContent = '';
    $('analytics-coverage').textContent = '';
  }
}

async function refreshSession() {
  if (!refreshRequest) {
    refreshRequest = (async () => {
      const response = await jsonRequest('/auth/refresh', {});
      if (!response.ok) return false;
      accessToken = (await response.json()).access_token;
      return true;
    })().finally(() => { refreshRequest = undefined; });
  }
  return refreshRequest;
}

async function request(path, options = {}) {
  const send = () => fetch(path, {
    ...options,
    headers: {...options.headers, Authorization: `Bearer ${accessToken}`},
  });
  let response = await send();
  if (response.status === 401 && await refreshSession()) response = await send();
  if (response.status === 401) setAccount(false);
  if (!response.ok) {
    const error = new Error(errors[response.status] || 'The request failed.');
    error.status = response.status;
    throw error;
  }
  return response;
}

function notify(message) {
  $('status').textContent = message;
}

async function action(button, callback) {
  button.disabled = true;
  notify('');
  try {
    await callback();
  } catch (error) {
    notify(error.message || 'Check your connection and try again.');
  } finally {
    button.disabled = false;
  }
}

function renderLink(link) {
  const row = document.createElement('li');
  row.className = 'link-entry';
  const address = document.createElement('div');
  address.className = 'link-address';
  const anchor = document.createElement('a');
  const shortUrl = new URL(link.short_link);
  if (shortUrl.protocol === 'https:' || shortUrl.protocol === 'http:') {
    anchor.href = shortUrl.href;
    anchor.target = '_blank';
    anchor.rel = 'noopener noreferrer';
  }
  anchor.textContent = link.short_link;
  const destination = document.createElement('span');
  destination.className = 'destination';
  destination.textContent = link.original_link;
  address.append(anchor, destination);
  const actions = document.createElement('div');
  actions.className = 'link-actions';
  const count = document.createElement('span');
  count.className = 'clicks';
  count.textContent = `${link.clicks.toLocaleString()} ${link.clicks === 1 ? 'transition' : 'transitions'} total`;
  const copy = document.createElement('button');
  copy.className = 'quiet';
  copy.textContent = 'Copy';
  copy.addEventListener('click', () => action(copy, async () => {
    await navigator.clipboard.writeText(shortUrl.href);
    notify('Short link copied.');
  }));
  const remove = document.createElement('button');
  remove.className = 'quiet';
  remove.textContent = 'Delete';
  remove.addEventListener('click', () => action(remove, async () => {
    if (!window.confirm('Delete this short link?')) return;
    await request(`/links/${encodeURIComponent(link.short_code)}`, {method: 'DELETE'});
    await loadLinks();
    notify('Link deleted.');
  }));
  const statistics = [7, 30].map(days => {
    const button = document.createElement('button');
    button.className = 'quiet';
    button.textContent = `${days}-day statistics`;
    button.addEventListener('click', () => action(button, () => loadAnalytics(link.short_code, days)));
    return button;
  });
  actions.append(count, copy, ...statistics, remove);
  row.append(address, actions);
  return row;
}

async function loadAnalytics(code, days) {
  $('analytics').hidden = false;
  $('analytics-title').textContent = `Statistics: ${code}`;
  $('analytics-days').replaceChildren();
  $('analytics-coverage').textContent = '';
  $('analytics-summary').textContent = 'Loading statistics…';
  const end = new Date();
  end.setUTCHours(0, 0, 0, 0);
  end.setUTCDate(end.getUTCDate() + 1);
  const start = new Date(end);
  start.setUTCDate(start.getUTCDate() - days);
  const period = new URLSearchParams({
    from: start.toISOString().slice(0, 10), to: end.toISOString().slice(0, 10),
  });
  try {
    const response = await request(`/links/${encodeURIComponent(code)}/analytics?${period}`);
    const report = await response.json();
    $('analytics-summary').textContent = `${report.total.toLocaleString()} transitions over ${days} UTC days.`;
    $('analytics-coverage').textContent = `Available history starts at ${report.coverage_start}. Counts may be delayed.`;
    const maximum = Math.max(1, ...report.days.map(day => day.clicks));
    for (const day of report.days) {
      const row = document.createElement('li');
      const date = document.createElement('time');
      date.textContent = day.date;
      date.dateTime = day.date;
      const bar = document.createElement('meter');
      bar.max = maximum;
      bar.value = day.clicks;
      bar.setAttribute('aria-label', `${day.clicks} transitions`);
      const count = document.createElement('span');
      count.textContent = day.clicks.toLocaleString();
      row.append(date, bar, count);
      $('analytics-days').append(row);
    }
  } catch (error) {
    $('analytics-summary').textContent = 'Statistics temporarily unavailable. Try again later.';
    throw error;
  }
}

async function loadLinks(after) {
  const query = new URLSearchParams({limit: '25'});
  if (after) query.set('after', after);
  const response = await request(`/links?${query}`);
  const page = await response.json();
  if (!after) $('link-list').replaceChildren();
  if (!after && page.links.length === 0) {
    const empty = document.createElement('li');
    empty.textContent = 'Add a destination above to create your first short link.';
    $('link-list').append(empty);
  }
  $('link-list').append(...page.links.map(renderLink));
  nextCursor = page.next_cursor;
  $('more').hidden = !nextCursor;
}

$('switch-mode').addEventListener('click', () => {
  accountMode = accountMode === 'login' ? 'register' : 'login';
  const registering = accountMode === 'register';
  $('credentials').querySelector('[type=submit]').textContent =
    registering ? 'Create account' : 'Sign in';
  $('invite-field').hidden = !registering;
  $('invite-code').required = registering;
  $('switch-mode').textContent = registering ? 'Use an existing account' : 'Create an account';
  $('password').autocomplete = registering ? 'new-password' : 'current-password';
  $('password').minLength = registering ? 12 : 0;
});

$('credentials').addEventListener('submit', (event) => {
  event.preventDefault();
  const form = event.currentTarget;
  action(event.submitter, async () => {
    const attempt = accountMode;
    const payload = Object.fromEntries(new FormData(form));
    if (attempt === 'login') delete payload.invite_code;
    const response = await jsonRequest(`/auth/${attempt}`, payload);
    if (!response.ok) {
      if (response.status === 400 && attempt === 'register') {
        const body = await response.json().catch(() => ({}));
        if (body.code === 'invalid_invite') {
          throw new Error('The invite code is invalid or expired.');
        }
      }
      if (response.status === 403) {
        throw new Error('Registration is closed.');
      }
      throw new Error(response.status === 401 ? 'Check your email and password.' : errors[response.status]);
    }
    accessToken = (await response.json()).access_token;
    form.reset();
    $('invite-field').hidden = true;
    $('invite-code').required = false;
    accountMode = 'login';
    $('switch-mode').textContent = 'Create an account';
    $('credentials').querySelector('[type=submit]').textContent = 'Sign in';
    setAccount(true);
    await loadLinks();
  });
});

$('create').addEventListener('submit', (event) => {
  event.preventDefault();
  action(event.submitter, async () => {
    const input = $('destination');
    await request('/links', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({original_link: input.value}),
    });
    input.value = '';
    await loadLinks();
    notify('Short link created.');
  });
});

$('logout').addEventListener('click', () => action($('logout'), async () => {
  if (!leaveNote()) return;
  const response = await jsonRequest('/auth/logout', {});
  if (!response.ok && response.status !== 401) throw new Error(errors[response.status]);
  setAccount(false);
  notify('Signed out.');
}));
$('reload').addEventListener('click', () => action($('reload'), () => loadLinks()));
$('more').addEventListener('click', () => action($('more'), () => loadLinks(nextCursor)));
$('close-analytics').addEventListener('click', () => { $('analytics').hidden = true; });

(async () => {
  try {
    const signedIn = await refreshSession();
    setAccount(signedIn);
    if (signedIn) await loadLinks();
  } catch {
    setAccount(false);
    notify('Check your connection and try again.');
  }
})();

let activeNote = null;
let noteDirty = false;
let notesCursor;
let serverNote = null;
let noteFilter = {query: '', tag: ''};
function draftContent() {
  return {title: $('note-title').value, body: $('note-body').value,
    tags: $('note-tags').value.split(',').map(tag => tag.trim()).filter(Boolean)};
}
function leaveNote() {
  return !noteDirty || confirm('Discard unsaved note changes?');
}
function showNote(note) {
  activeNote = note;
  $('note-title').value = note ? note.title : '';
  $('note-body').value = note ? note.body : '';
  $('note-tags').value = note ? note.tags.join(', ') : '';
  noteDirty = false;
  $('note-state').textContent = note ? `Saved version ${note.version}` : 'New note';
  $('delete-note').hidden = !note;
  $('note-conflict').hidden = true;
  $('server-note').textContent = '';
  serverNote = null;
  updateNotePreview();
}
async function loadNotes(cursor) {
  const filter = {...noteFilter, limit: 20};
  if (cursor) filter.cursor = cursor;
  const response = filter.query ? await request('/notes/search', {
    method: 'POST', headers: {'Content-Type': 'application/json'}, body: JSON.stringify(filter),
  }) : await request(`/notes?${new URLSearchParams({tag: filter.tag, limit: '20', ...(cursor ? {cursor} : {})})}`);
  const page = await response.json();
  if (!cursor) $('note-list').replaceChildren();
  for (const note of page.notes) {
    const row = document.createElement('li');
    const button = document.createElement('button');
    button.type = 'button'; button.textContent = note.title || '(Untitled)';
    button.addEventListener('click', () => action(button, async () => {
      if (!leaveNote()) return;
      const opened = await request(`/notes/${encodeURIComponent(note.id)}`);
      showNote(await opened.json());
    }));
    row.append(button); $('note-list').append(row);
  }
  notesCursor = page.cursor;
  $('notes-more').hidden = !notesCursor;
}
$('new-note').addEventListener('click', () => { if (leaveNote()) showNote(null); });
$('find-notes').addEventListener('submit', event => {
  event.preventDefault();
  noteFilter = {query: $('notes-query').value, tag: $('notes-filter-tag').value};
  action(event.submitter, () => loadNotes());
});
$('notes-more').addEventListener('click', () => action($('notes-more'), () => loadNotes(notesCursor)));
$('note-editor').addEventListener('input', () => {
  noteDirty = true; $('note-state').textContent = 'Unsaved changes';
  updateNotePreview();
});
$('note-editor').addEventListener('submit', event => {
  event.preventDefault();
  action(event.submitter, async () => {
    const draft = draftContent();
    if (new TextEncoder().encode(draft.body).length > 65536) throw new Error('Note text exceeds 64 KiB.');
    const selected = activeNote;
    try {
      const response = await request(selected ? `/notes/${encodeURIComponent(selected.id)}` : '/notes', {
        method: selected ? 'PATCH' : 'POST', headers: {'Content-Type': 'application/json'},
        body: JSON.stringify({...draft, ...(selected ? {version: selected.version} : {})}),
      });
      const saved = await response.json();
      if (activeNote === selected) {
        if (JSON.stringify(draftContent()) === JSON.stringify(draft)) showNote(saved);
        else activeNote = saved;
      }
      await loadNotes();
    } catch (error) {
      if (error.status === 409) {
        $('note-conflict').hidden = false;
        throw new Error('Another tab changed this note. Your draft is preserved.');
      }
      if (error.status === 503) throw new Error('Notes unavailable. Your draft is preserved; try saving again.');
      throw error;
    }
  });
});
$('compare-note').addEventListener('click', () => action($('compare-note'), async () => {
  if (!activeNote) return;
  const response = await request(`/notes/${encodeURIComponent(activeNote.id)}`);
  serverNote = await response.json();
  $('server-note').textContent = `Version ${serverNote.version}\n${serverNote.title}\n${serverNote.body}\n${serverNote.tags.join(', ')}`;
}));
$('use-server-note').addEventListener('click', () => {
  if (serverNote && leaveNote()) showNote(serverNote);
});
$('delete-note').addEventListener('click', () => action($('delete-note'), async () => {
  if (!activeNote || !confirm('Delete this note and discard its draft?')) return;
  try {
    await request(`/notes/${encodeURIComponent(activeNote.id)}?version=${activeNote.version}`, {method: 'DELETE'});
    showNote(null); await loadNotes();
  } catch (error) {
    if (error.status === 409) {
      $('note-conflict').hidden = false;
      throw new Error('The note changed. Your draft is preserved; compare before deleting.');
    }
    throw error;
  }
}));
if (typeof window !== 'undefined') window.addEventListener('beforeunload', event => {
  if (noteDirty) { event.preventDefault(); event.returnValue = ''; }
});

// Markdown is built with DOM nodes. Raw HTML is always plain text.
function markdownUrl(value) {
  try {
    const url = new URL(value);
    return ['https:', 'http:'].includes(url.protocol) && !url.username && !url.password ? url.href : null;
  } catch { return null; }
}
function markdownInline(parent, text) {
  const pattern = /(!?\[([^\]\n]*)\]\(([^\s)]+)\)|`([^`]+)`|\*\*([^*]+)\*\*|\*([^*]+)\*)/g;
  let start = 0;
  for (const match of text.matchAll(pattern)) {
    parent.append(document.createTextNode(text.slice(start, match.index)));
    const url = match[3] && markdownUrl(match[3]);
    if (url && match[0].startsWith('!')) {
      const image = document.createElement('img');
      image.alt = match[2]; image.loading = 'lazy'; image.decoding = 'async';
      image.referrerPolicy = 'no-referrer'; image.src = url;
      parent.append(image);
    } else if (url) {
      const link = document.createElement('a'); link.href = url; link.textContent = match[2];
      link.target = '_blank'; link.rel = 'noopener noreferrer'; link.referrerPolicy = 'no-referrer';
      parent.append(link);
    } else if (match[4] || match[5] || match[6]) {
      const node = document.createElement(match[4] ? 'code' : match[5] ? 'strong' : 'em');
      node.textContent = match[4] || match[5] || match[6]; parent.append(node);
    } else parent.append(document.createTextNode(match[0]));
    start = match.index + match[0].length;
  }
  parent.append(document.createTextNode(text.slice(start)));
}
function renderMarkdown(text, target) {
  target.replaceChildren();
  let code = null;
  for (const line of text.split(/\r?\n/)) {
    if (line.startsWith('```')) {
      if (code) code = null;
      else { const pre = document.createElement('pre'); code = document.createElement('code'); pre.append(code); target.append(pre); }
      continue;
    }
    if (code) { code.textContent += line + '\n'; continue; }
    const heading = /^(#{1,6})\s+(.*)$/.exec(line);
    const item = /^[-*]\s+(.*)$/.exec(line);
    const quote = /^>\s?(.*)$/.exec(line);
    const node = document.createElement(heading ? 'h' + heading[1].length : item ? 'ul' : quote ? 'blockquote' : 'p');
    const content = item ? document.createElement('li') : node;
    markdownInline(content, heading ? heading[2] : item ? item[1] : quote ? quote[1] : line);
    if (item) node.append(content);
    target.append(node);
  }
}
function updateNotePreview() {
  if ($('note-preview').open) renderMarkdown($('note-body').value, $('note-rendered'));
  else $('note-rendered').replaceChildren();
}
$('note-preview').addEventListener('toggle', updateNotePreview);
const noteFileLimit = 8 * 1024 * 1024;
function validateImportedNote(note) {
  if (!note || typeof note.title !== 'string' || typeof note.body !== 'string' ||
      !Array.isArray(note.tags) || note.tags.some(tag => typeof tag !== 'string' || !tag || [...tag].length > 64) ||
      [...note.title].length > 200 || new TextEncoder().encode(note.body).length > 65536 ||
      note.tags.length > 10 || new Set(note.tags).size !== note.tags.length ||
      !(note.title.trim() || note.body.trim())) throw new Error('Invalid note: check title, text and tags limits.');
  return {title: note.title, body: note.body, tags: note.tags};
}
function parseNoteImport(text, filename) {
  if (/\.(md|markdown)$/i.test(filename)) {
    const metadata = /^---\r?\ntitle: (.+)\r?\ntags: (.+)\r?\n---\r?\n\r?\n/.exec(text);
    if (metadata) return {markdown: true, notes: [validateImportedNote({
      title: JSON.parse(metadata[1]), tags: JSON.parse(metadata[2]), body: text.slice(metadata[0].length),
    })]};
    const title = /^#\s+(.+)$/m.exec(text);
    return {markdown: true, notes: [validateImportedNote({title: title ? title[1] : filename.replace(/\.[^.]+$/, ''), body: text, tags: []})]};
  }
  const value = JSON.parse(text);
  const notes = Array.isArray(value) ? value : Array.isArray(value?.notes) ? value.notes : [value];
  if (!notes.length || notes.length > 10000) throw new Error('Import must contain 1–10000 notes.');
  return {markdown: false, notes: notes.map(validateImportedNote)};
}
function downloadNoteFile(filename, text, type) {
  if (new TextEncoder().encode(text).length > noteFileLimit) throw new Error('Export exceeds 8 MiB. Export notes separately.');
  const url = URL.createObjectURL(new Blob([text], {type}));
  const link = document.createElement('a'); link.href = url; link.download = filename; link.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}
$('export-note-json').addEventListener('click', () => action($('export-note-json'), async () => {
  downloadNoteFile('athena-note.json', JSON.stringify({format: 'athena-notes', version: 1, notes: [draftContent()]}, null, 2), 'application/json');
}));
$('export-note-md').addEventListener('click', () => action($('export-note-md'), async () => {
  const draft = draftContent();
  const metadata = `---\ntitle: ${JSON.stringify(draft.title)}\ntags: ${JSON.stringify(draft.tags)}\n---\n\n`;
  downloadNoteFile('athena-note.md', metadata + draft.body, 'text/markdown;charset=utf-8');
}));
$('export-notes').addEventListener('click', () => action($('export-notes'), async () => {
  const notes = []; let cursor; let bytes = 0;
  do {
    const query = new URLSearchParams({limit: '50', ...(cursor ? {cursor} : {})});
    const page = await (await request(`/notes?${query}`)).json();
    for (const note of page.notes) {
      bytes += new TextEncoder().encode(JSON.stringify(note)).length;
      if (bytes > noteFileLimit || notes.length >= 10000) throw new Error('Export limit reached. Export notes separately.');
      notes.push(note);
    }
    cursor = page.cursor;
  } while (cursor);
  downloadNoteFile('athena-notes.json', JSON.stringify({format: 'athena-notes', version: 1, notes}, null, 2), 'application/json');
}));
$('import-notes').addEventListener('change', () => action($('import-notes'), async () => {
  const file = $('import-notes').files[0]; if (!file) return;
  if (file.size > noteFileLimit) throw new Error('Import exceeds 8 MiB.');
  const text = new TextDecoder('utf-8', {fatal: true}).decode(await file.arrayBuffer());
  const imported = parseNoteImport(text, file.name);
  if (imported.markdown) {
    if (!leaveNote()) return;
    showNote({...imported.notes[0], version: 0}); activeNote = null; noteDirty = true;
    $('delete-note').hidden = true; $('note-state').textContent = 'Imported draft — save to keep it';
    return;
  }
  if (!confirm(`Create ${imported.notes.length} new notes? Existing notes remain unchanged.`)) return;
  let saved = 0;
  try {
    for (const note of imported.notes) {
      await request('/notes', {method: 'POST', headers: {'Content-Type': 'application/json'}, body: JSON.stringify(note)});
      ++saved; notify(`Imported ${saved} of ${imported.notes.length} notes.`);
    }
  } catch (error) {
    throw new Error(`Import stopped after ${saved} confirmed saves. Check the list before retrying; the last request may have saved too. ${error.message}`);
  } finally { await loadNotes().catch(() => {}); }
}));
