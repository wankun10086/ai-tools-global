import { accountText } from './account-ui';
import type { Lang } from './locales';
import { validateBilling } from '../../server/billing.mjs';

type Session = { user: null | { username:string; role:'user'|'admin'; mustChangePassword:boolean } };
type Member = { username:string; enabled:boolean; mustChangePassword:boolean };
type View = 'login' | 'register' | 'account' | 'create' | 'change';
type Decision = 'approved' | 'rejected' | 'revoked';
type ProjectAccess = { project:string; status:'pending'|Decision; updatedAt:number };
type AccessRequest = ProjectAccess & { id:number; username:string; note?:string };
type Billing = { project:string; price:string; instructions:string; checkout:string };

function notifyAccessChanged() {
  document.dispatchEvent(new Event('rb:access-changed'));
}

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
  const projects = get('.project-list');
  const settings = get<HTMLDetailsElement>('.billing-settings');
  const billingForms = get('.billing-forms');
  const search = get<HTMLInputElement>('.review-tools input');
  const empty = get('.no-projects');
  const projectLinks = new Map(Array.from(document.querySelectorAll<HTMLAnchorElement>('a[data-paid-project]'),
    link => [link.dataset.paidProject!,link]));
  const dateFormat = new Intl.DateTimeFormat(document.documentElement.lang, {dateStyle:'medium',timeStyle:'short'});
  let user: Session['user'] = null;
  let view: View = 'login';
  let pending: AbortController | undefined;
  let previousHash = '';

  function message(text = '', error = false) {
    notice.textContent = text;
    notice.classList.toggle('error', error);
    if (error) notice.scrollIntoView({ block:'nearest' });
  }

  function clearLists() {
    settings.open = false;
    settings.hidden = true;
    billingForms.replaceChildren();
    search.value = '';
    projects.replaceChildren();
    empty.hidden = true;
    list.replaceChildren();
    get('.empty').hidden = true;
  }

  function setUser(next:Session['user']) {
    user = dialog.open ? next : null;
    const label = next ? t.account : t.login;
    trigger.setAttribute('aria-label', label);
    trigger.classList.toggle('signed-in', !!next);
    get('.account-trigger span').textContent = label;
    get('.identity strong').textContent = user?.username ?? '';
    get('.identity span').textContent = user ? t[user.role] : '';
    clearLists();
  }

  function render(next:View) {
    view = next;
    form.reset();
    message();
    retry.hidden = true;
    heading.textContent = t[view];
    const admin = user?.role === 'admin' && !user.mustChangePassword;
    get('.identity').hidden = get('.profile-tools').hidden = logout.hidden = !user;
    get('.change').hidden = view !== 'account';
    get('.overview').hidden = view !== 'account';
    get('.management').hidden = get('.review-tools').hidden = !admin;
    get('#account-projects').textContent = admin ? t.requests : t.projects;
    form.hidden = view === 'account';
    get('.username').hidden = username.disabled = view === 'change';
    username.autocomplete = view === 'create' ? 'off' : 'username';
    const creating = view === 'create' || view === 'register';
    get('#username-hint').hidden = !creating;
    get('.current').hidden = password.disabled = creating;
    get('.current label').textContent = view === 'change' ? t.current : t.password;
    get('.replacement').hidden = replacement.disabled = confirmation.disabled = view === 'login';
    get('.replacement label').textContent = view === 'register' ? t.password : view === 'create' ? t.temporary : t.next;
    get('.instruction').hidden = view !== 'create' && !user?.mustChangePassword;
    get('.instruction').textContent = view === 'create' ? t.firstUse : t.firstLogin;
    get('.submit').textContent = t[view];
    get('.access').hidden = view !== 'login' && view !== 'register';
    get('.access span').textContent = view === 'register' ? t.returning : t.join;
    get('.account-switch').textContent = view === 'register' ? t.login : t.register;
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
      task.abort();
      const code = error instanceof Error && Object.hasOwn(t.errors, error.message)
        ? error.message as keyof typeof t.errors : 'unavailable';
      if (code === 'unauthorized' || code === 'forbidden') {
        setUser(null);
        render('login');
        notifyAccessChanged();
      }
      if (code === 'conflict') projects.replaceChildren();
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
      toggle.disabled = !!pending;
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

  function filterProjects() {
    const query = search.value.trim().toLowerCase();
    let visible = 0;
    for (const row of projects.querySelectorAll('li')) {
      row.hidden = !row.querySelector('strong')!.textContent.toLowerCase().includes(query);
      if (!row.hidden) visible++;
    }
    empty.hidden = !!visible;
    empty.textContent = projects.childElementCount ? t.noMatches : user?.role === 'admin' ? t.noRequests : t.noProjects;
    if (user?.role === 'user' && !projects.childElementCount) {
      for (const link of projectLinks.values()) {
        const detail = document.createElement('a');
        detail.href = link.href;
        detail.textContent = link.textContent;
        empty.append(' ', detail);
      }
    }
  }
  search.addEventListener('input', filterProjects);

  function reviewActions(item:AccessRequest, project:string) {
    const actions = document.createElement('div');
    actions.className = 'decisions';
    const choices:Decision[] = item.status === 'pending' ? ['approved','rejected'] : ['revoked'];
    for (const decision of choices) {
      const button = document.createElement('button');
      button.type = 'button';
      button.disabled = !!pending;
      button.dataset.decision = decision;
      button.textContent = t.decision[decision];
      button.setAttribute('aria-label', [button.textContent, item.username, project].join(' · '));
      button.onclick = () => {
        const question = t.confirmReview[decision].replace('{name}', item.username).replace('{project}', project);
        if (pending || !window.confirm(decision === 'approved' ? t.verify + '\n\n' + question : question)) return;
        run(async signal => {
          await request(signal, 'review', {id:item.id, decision});
          notifyAccessChanged();
          actions.remove();
          await loadProjects(signal);
        });
      };
      actions.append(button);
    }
    return actions;
  }

  function projectRow(item:ProjectAccess | AccessRequest) {
    const row = document.createElement('li');
    row.dataset.status = item.status;
    const link = projectLinks.get(item.project);
    const project = link?.textContent.trim() || item.project;
    const summary = document.createElement('div');
    summary.className = 'summary';
    const title = document.createElement('strong');
    if ('username' in item) title.append(item.username + ' · ');
    if (link) {
      const detail = document.createElement('a');
      detail.href = link.href;
      detail.textContent = project;
      title.append(detail);
    } else title.append(project);
    const status = document.createElement('span');
    status.className = 'status';
    status.textContent = t.status[item.status];
    summary.append(title, status);
    const time = document.createElement('time');
    time.dateTime = new Date(item.updatedAt).toISOString();
    time.textContent = dateFormat.format(item.updatedAt);
    row.append(summary, time);
    if ('username' in item) {
      if (item.note) {
        const reference = document.createElement('div');
        reference.className = 'reference';
        const label = document.createElement('small');
        label.textContent = t.note;
        const value = document.createElement('bdi');
        value.textContent = item.note;
        reference.append(label, value);
        row.append(reference);
      }
      if (item.status === 'pending' || item.status === 'approved') row.append(reviewActions(item, project));
    } else if (link && (item.status === 'rejected' || item.status === 'revoked')) {
      const again = document.createElement('a');
      again.href = link.href;
      again.textContent = t.again;
      again.className = 'again';
      row.append(again);
    }
    return row;
  }

  async function loadProjects(signal:AbortSignal) {
    const records = user?.role === 'admin'
      ? (await request<{requests:AccessRequest[]}>(signal, 'requests')).requests
      : (await request<{access:ProjectAccess[]}>(signal, 'access')).access;
    records.sort((a,b) => Number(b.status === 'pending') - Number(a.status === 'pending') || b.updatedAt - a.updatedAt);
    projects.replaceChildren(...records.map(projectRow));
    filterProjects();
  }

  function billingForm(row:Billing) {
    const {project} = row;
    const b = t.billing;
    const editor = document.createElement('form');
    editor.dataset.project = project;
    editor.method = 'dialog';
    editor.autocomplete = 'off';
    editor.noValidate = true;
    const title = document.createElement('strong');
    title.textContent = projectLinks.get(project)!.textContent;
    editor.append(title);
    function field(name:'price'|'instructions'|'checkout', limit:number) {
      const label = document.createElement('label');
      label.textContent = b[name];
      const input = document.createElement('input');
      input.name = name;
      input.type = name === 'checkout' ? 'url' : 'text';
      input.maxLength = limit;
      input.value = row[name];
      label.append(input);
      editor.append(label);
      return input;
    }
    const price = field('price', 48);
    const instructions = field('instructions', 300);
    const checkout = field('checkout', 240);
    const hint = document.createElement('small');
    hint.textContent = b.providers;
    const save = document.createElement('button');
    save.type = 'submit';
    save.disabled = !!pending;
    save.textContent = b.save;
    const result = document.createElement('p');
    result.setAttribute('role','status');
    editor.append(hint, save, result);
    editor.oninput = () => { result.textContent = ''; };
    editor.onsubmit = event => {
      event.preventDefault();
      if (pending || view !== 'account' || user?.role !== 'admin' || user.mustChangePassword) return;
      const fields = validateBilling({price:price.value, instructions:instructions.value, checkout:checkout.value});
      result.classList.toggle('error', !fields);
      if (!fields) {
        result.textContent = checkout.value.trim() && !price.value.trim() ? b.missingPrice : b.invalid;
        return;
      }
      result.textContent = '';
      run(async signal => {
        price.readOnly = instructions.readOnly = checkout.readOnly = true;
        try {
          await request(signal, 'billing', {project, ...fields});
          result.textContent = b.saved;
          notifyAccessChanged();
        } finally {
          price.readOnly = instructions.readOnly = checkout.readOnly = false;
        }
      });
    };
    return editor;
  }

  async function loadBilling(signal:AbortSignal) {
    const {billing} = await request<{billing:Billing[]}>(signal, 'billing');
    const available = billing.filter(row => projectLinks.has(row.project));
    billingForms.replaceChildren(...available.map(billingForm));
    settings.hidden = !available.length;
  }

  async function displaySession(signal:AbortSignal, session:Session, changed = false) {
    const expired = !session.user && trigger.classList.contains('signed-in');
    setUser(session.user);
    if (changed || expired) notifyAccessChanged();
    if (!dialog.open) return;
    render(!user ? 'login' : user.mustChangePassword ? 'change' : 'account');
    if (view !== 'account') return;
    if (user?.role === 'admin') await Promise.all([loadProjects(signal), loadUsers(signal), loadBilling(signal)]);
    else await loadProjects(signal);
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
        await displaySession(signal, session, true);
        message(t.saved);
      } else if (view === 'login' || view === 'register') {
        const session = await request<Session>(signal, view, {
          username:name, password:view === 'register' ? replacement.value : password.value
        });
        await displaySession(signal, session, true);
      }
    });
  });

  get('.account-switch').onclick = () => { if (!pending) render(view === 'login' ? 'register' : 'login'); };
  get('.create').onclick = () => { if (!pending) render('create'); };
  get('.change').onclick = () => { if (!pending) render('change'); };
  get('.back').onclick = () => { if (!pending) render('account'); };
  retry.onclick = get('.refresh').onclick = refresh;
  logout.onclick = () => run(async signal => {
    await request(signal, 'logout', {});
    setUser(null);
    render('login');
    notifyAccessChanged();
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
    clearLists();
    get('.identity strong').textContent = get('.identity span').textContent = '';
    render('login');
  }
  trigger.onclick = open;
  get('.close').onclick = () => dialog.close();
  dialog.onclose = () => {
    trigger.setAttribute('aria-expanded', 'false');
    clear();
    if (location.hash === '#account') history.replaceState(history.state, '', location.pathname + location.search + previousHash);
    notifyAccessChanged();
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
