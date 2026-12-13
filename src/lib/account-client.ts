import { accountText } from './account-ui';
import type { Lang } from './locales';

type Session = { user: null | { username:string; role:'user'|'admin'; mustChangePassword:boolean } };
type Member = { username:string; enabled:boolean; mustChangePassword:boolean };
type View = 'login' | 'account' | 'create' | 'change';

async function request<T>(signal:AbortSignal, endpoint:string, body?:object):Promise<T> {
  const response = await fetch('/api/auth/' + endpoint + '/', {
    signal, mode:'same-origin', credentials:'same-origin', redirect:'error', cache:'no-store',
    ...(body && { method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify(body) })
  });
  const data = await response.json();
  signal.throwIfAborted();
  if (!response.ok) throw new Error(data?.error);
  return data;
}

export function mountAccount(root:HTMLElement) {
  const t = accountText[root.dataset.lang as Lang];
  const get = <T extends HTMLElement = HTMLElement>(selector:string) => root.querySelector<T>(selector)!;
  const trigger = get<HTMLButtonElement>('.account-trigger');
  const dialog = get<HTMLDialogElement>('dialog');
  const heading = get('h2');
  const notice = get('.notice');
  const controls = get('.controls');
  const retry = get('.retry');
  const logout = get('.logout');
  const form = get<HTMLFormElement>('form');
  const username = get<HTMLInputElement>('#account-username');
  const password = get<HTMLInputElement>('#account-password');
  const replacement = get<HTMLInputElement>('#account-new');
  const confirmation = get<HTMLInputElement>('#account-confirm');
  const list = get('.users');
  let user: Session['user'] = null;
  let view: View = 'login';
  let pending: AbortController | undefined;
  let previousHash = '';

  function message(text = '', error = false) {
    notice.textContent = text;
    notice.classList.toggle('error', error);
    if (error) notice.scrollIntoView({ block:'nearest' });
  }

  function setUser(next:Session['user']) {
    user = dialog.open ? next : null;
    const label = next ? t.account : t.login;
    trigger.setAttribute('aria-label', label);
    trigger.classList.toggle('signed-in', !!next);
    get('.account-trigger span').textContent = label;
    get('.identity strong').textContent = user?.username ?? '';
    get('.identity span').textContent = user ? t[user.role] : '';
    list.replaceChildren();
    get('.empty').hidden = true;
  }

  function render(next:View) {
    view = next;
    form.reset();
    message();
    retry.hidden = true;
    heading.textContent = t[view];
    get('.identity').hidden = logout.hidden = !user;
    get('.overview').hidden = view !== 'account';
    get('.management').hidden = user?.role !== 'admin' || user.mustChangePassword;
    form.hidden = view === 'account';
    get('.username').hidden = username.disabled = view === 'change';
    username.autocomplete = view === 'create' ? 'off' : 'username';
    get('#username-hint').hidden = view !== 'create';
    get('.current').hidden = password.disabled = view === 'create';
    get('.current label').textContent = view === 'change' ? t.current : t.password;
    get('.replacement').hidden = replacement.disabled = confirmation.disabled = view === 'login';
    get('.replacement label').textContent = view === 'create' ? t.temporary : t.next;
    get('.instruction').hidden = view !== 'create' && !user?.mustChangePassword;
    get('.instruction').textContent = view === 'create' ? t.firstUse : t.firstLogin;
    get('.submit').textContent = t[view];
    get('.access').hidden = view !== 'login';
    get('.back').hidden = !user || user.mustChangePassword;
    dialog.scrollTop = 0;
    if (dialog.open) (view === 'account' ? heading : view === 'change' ? password : username).focus();
  }

  function busy(active:boolean) {
    controls.setAttribute('aria-busy', String(active));
    controls.querySelectorAll('button').forEach(button => button.disabled = active);
  }

  // Serialize operations. Closing the dialog invalidates any response still in flight.
  async function run(action:(signal:AbortSignal)=>Promise<void>) {
    if (pending) return;
    const task = pending = new AbortController();
    const timer = window.setTimeout(() => task.abort(), 20000);
    busy(true);
    message(t.loading);
    try {
      await action(task.signal);
      if (notice.textContent === t.loading) message();
    } catch (error) {
      if (task !== pending) return;
      const code = error instanceof Error && Object.hasOwn(t.errors, error.message)
        ? error.message as keyof typeof t.errors : 'unavailable';
      if (code === 'unauthorized' || code === 'forbidden') {
        setUser(null);
        render('login');
      }
      if (code === 'unavailable' || form.hidden) retry.hidden = false;
      password.value = replacement.value = confirmation.value = '';
      message(t.errors[code], true);
    } finally {
      clearTimeout(timer);
      if (task === pending) {
        pending = undefined;
        busy(false);
      }
    }
  }

  async function loadUsers(signal:AbortSignal) {
    const {users} = await request<{users:Member[]}>(signal, 'users');
    get('.empty').hidden = !!users.length;
    list.replaceChildren(...users.map(member => {
      const row = document.createElement('li');
      const name = document.createElement('strong');
      name.textContent = member.username;
      if (!member.enabled || member.mustChangePassword) {
        const status = document.createElement('small');
        status.textContent = member.enabled ? t.pending : t.disabled;
        name.append(status);
      }
      const toggle = document.createElement('button');
      toggle.type = 'button';
      toggle.textContent = member.enabled ? t.disable : t.enable;
      toggle.setAttribute('aria-label', toggle.textContent + ' ' + member.username);
      toggle.addEventListener('click', () => {
        if (pending || (member.enabled && !window.confirm(t.confirmDisable.replace('{name}', member.username)))) return;
        run(async signal => {
          await request(signal, 'status', {username:member.username, enabled:!member.enabled});
          await loadUsers(signal);
        });
      });
      row.append(name, toggle);
      return row;
    }));
  }

  async function displaySession(signal:AbortSignal, session:Session) {
    setUser(session.user);
    if (!dialog.open) return;
    render(!user ? 'login' : user.mustChangePassword ? 'change' : 'account');
    if (view === 'account' && user?.role === 'admin') await loadUsers(signal);
  }

  function refresh() {
    run(async signal => displaySession(signal, await request<Session>(signal, 'session')));
  }

  form.addEventListener('submit', event => {
    event.preventDefault();
    if (pending) return;
    const name = username.value.trim();
    if (view !== 'change' && !/^[A-Za-z0-9][A-Za-z0-9._-]{2,31}$/.test(name)) {
      message(t.errors.invalid_username, true);
      username.focus();
      return;
    }
    if (view !== 'login') {
      const length = Array.from(replacement.value).length;
      if (length < 15 || length > 128 || !replacement.value.trim()) {
        message(t.errors.invalid_password, true);
        replacement.focus();
        return;
      }
      if (replacement.value !== confirmation.value) {
        message(t.mismatch, true);
        confirmation.focus();
        return;
      }
    }
    run(async signal => {
      if (view === 'create') {
        await request(signal, 'users', {username:name, password:replacement.value});
        render('account');
        message(t.created);
        await loadUsers(signal);
      } else if (view === 'change') {
        const session = await request<Session>(signal, 'password', {
          currentPassword:password.value, newPassword:replacement.value
        });
        await displaySession(signal, session);
        message(t.saved);
      } else if (view === 'login') {
        const session = await request<Session>(signal, 'login', {username:name, password:password.value});
        await displaySession(signal, session);
      }
    });
  });

  get('.create').onclick = () => { if (!pending) render('create'); };
  get('.change').onclick = () => { if (!pending) render('change'); };
  get('.back').onclick = () => { if (!pending) render('account'); };
  retry.onclick = refresh;
  logout.onclick = () => run(async signal => {
    await request(signal, 'logout', {});
    setUser(null);
    render('login');
  });

  function open() {
    if (dialog.open) return;
    previousHash = location.hash === '#account' ? '' : location.hash;
    history.replaceState(history.state, '', '#account');
    form.hidden = retry.hidden = true;
    heading.textContent = t.account;
    dialog.showModal();
    trigger.setAttribute('aria-expanded', 'true');
    refresh();
  }
  function clear() {
    pending?.abort();
    pending = undefined;
    busy(false);
    // Keep only the signed-in indicator in the header, never account data or form values.
    user = null;
    list.replaceChildren();
    get('.identity strong').textContent = get('.identity span').textContent = '';
    render('login');
  }
  trigger.onclick = open;
  get('.close').onclick = () => dialog.close();
  dialog.onclose = () => {
    trigger.setAttribute('aria-expanded', 'false');
    clear();
    if (location.hash === '#account') history.replaceState(history.state, '', location.pathname + location.search + previousHash);
  };
  get<HTMLSelectElement>('select').onchange = event => {
    const tag = (event.target as HTMLSelectElement).value;
    const link = document.querySelector<HTMLAnchorElement>('a[data-switch][hreflang="' + tag + '"]');
    if (!link) return;
    const url = new URL(link.href);
    url.search = location.search;
    url.hash = 'account';
    location.assign(url);
  };
  window.addEventListener('hashchange', () => location.hash === '#account' ? open() : dialog.close());
  window.addEventListener('pagehide', clear);
  window.addEventListener('pageshow', event => { if (event.persisted) refresh(); });
  if (location.hash === '#account') open();
  else refresh();
}
