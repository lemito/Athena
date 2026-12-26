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
  $('logout').hidden = !signedIn;
  if (!signedIn) {
    accessToken = '';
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
  if (!response.ok) throw new Error(errors[response.status] || 'The request failed.');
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
