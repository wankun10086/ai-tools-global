import type { Lang } from './locales';
import { accessText } from './access-ui';

type Status = 'pending'|'approved'|'rejected'|'revoked';
type Entry = { project:string; status:Status };
type Billing = { project:string; instructions:string; price:string; checkout:string };
type Study = { id:string; label:string; alt:string; lesson:string; file:string };
type Content = { headline:string; description:string; steps:string[]; notes:string[]; guide:string[]; studies:Study[] };

async function api<T>(route:string, signal:AbortSignal, body?:object):Promise<T> {
  const r = await fetch('/api/auth/'+route+'/', {
    signal, mode:'same-origin', credentials:'same-origin', cache:'no-store', redirect:'error',
    ...(body ? {method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)} : {})
  });
  const result = await r.json();
  signal.throwIfAborted();
  if (!r.ok) throw new Error(result?.error);
  return result;
}

function list(parent:HTMLElement, items:string[]) {
  parent.replaceChildren(...items.map(item=>{
    const li=document.createElement('li');
    li.textContent=item;
    return li;
  }));
}

function gallery(parent:HTMLElement, project:string, studies:Study[], fullSize:string) {
  const media = (study:Study)=>'/api/auth/media/'+project+'/'+encodeURIComponent(study.file)+'/';
  const photo = document.createElement('img');
  const frame = document.createElement('a');
  frame.target='_blank';
  frame.rel='noopener noreferrer';
  frame.append(photo);
  const picker = document.createElement('nav');
  const caption = document.createElement('p');
  caption.setAttribute('aria-live','polite');
  function select(study:Study) {
    photo.src = frame.href = media(study);
    photo.alt=study.alt;
    frame.setAttribute('aria-label',study.label+' · '+fullSize);
    caption.textContent=study.lesson;
    for(const b of picker.querySelectorAll('button')) b.setAttribute('aria-pressed',String(study.id===b.value));
  }
  for (const study of studies) {
    const button=document.createElement('button');
    button.type='button';
    button.value=study.id;
    const image=document.createElement('img');
    image.src=media(study);
    image.alt='';
    button.append(image,study.label);
    button.onclick=()=>{
      select(study);
      const u=new URL(location.href);
      u.searchParams.set('study',study.id);
      history.replaceState(history.state,'',u);
    };
    picker.append(button);
  }
  const initial=new URL(location.href).searchParams.get('study');
  select(studies.find(s=>s.id===initial) ?? studies[0]);
  parent.replaceChildren(frame,picker,caption);
}

export function mountProject(root:HTMLElement) {
  const project=root.dataset.project!;
  const lang=root.dataset.lang as Lang;
  const t=accessText[lang];
  const get=<T extends HTMLElement=HTMLElement>(q:string)=>root.querySelector<T>(q)!;
  const home=root.classList.contains('compact');
  const link=get<HTMLAnchorElement>('.to-project');
  const box=get('.access-box');
  const status=get('.status');
  const action=get<HTMLButtonElement>('.sign');
  const refresh=get<HTMLButtonElement>('.refresh');
  const form=get<HTMLFormElement>('.apply');
  const reference=get<HTMLInputElement>('#reference');
  const submit=get<HTMLButtonElement>('.apply button');
  const feedback=get('.result');
  const checkout=get<HTMLAnchorElement>('.checkout');
  const content=get('.authorized');
  let running:AbortController|undefined;
  let decision:Status|undefined;
  let awaitingSignIn=false;
  let changed=false;

  function clear() {
    decision=undefined;
    if (home) {link.textContent=t.ask;return;}
    refresh.textContent=t.refresh;
    content.hidden=box.hidden=action.hidden=refresh.hidden=form.hidden=true;
    status.textContent=feedback.textContent='';
    form.reset();
    checkout.removeAttribute('href');
    get('.price').textContent=get('.instructions').textContent=checkout.textContent='';
    for(const el of content.querySelectorAll('.gallery, .explanation p, .explanation h2, ol, .lesson-block h2, ul')) el.replaceChildren();
    root.classList.remove('granted');
  }

  async function load() {
    running?.abort();
    const controller=running=new AbortController();
    const signal=AbortSignal.any([controller.signal,AbortSignal.timeout(18000)]);
    clear();
    try {
      const {user}=await api<{user:null|{mustChangePassword:boolean}}>('session',signal);
      if (!user || user.mustChangePassword) {
        if (!home) {
          box.hidden=action.hidden=false;
          action.textContent=user?t.account:t.ask;
          status.textContent=user?t.change:t.signin;
        }
        return;
      }
      if (awaitingSignIn) {
        awaitingSignIn=false;
        document.querySelector<HTMLDialogElement>('#account[open]')?.close();
      }
      const {access}=await api<{access:Entry[]}>('access',signal);
      decision=access.find(item=>item.project===project)?.status;
      if (home) {
        link.textContent=decision==='approved'?t.open:decision==='pending'?t.check:t.ask;
        return;
      }
      if (decision==='approved') {
        const data=await api<Content>('content/'+project+'/'+lang,signal);
        get('.explanation h2').textContent=data.headline;
        get('.explanation p').textContent=data.description;
        list(get('.explanation ol'),data.steps);
        get('.lesson-block h2').textContent=data.guide[0];
        list(get('.lesson-block ol'),data.guide.slice(1));
        list(get('.notes ul'),data.notes);
        gallery(get('.gallery'), project, data.studies,t.full);
        root.classList.add('granted');
        content.hidden=false;
        status.textContent=t.unlocked;
      } else {
        const {billing}=await api<{billing:Billing[]}>('billing',signal);
        const options=billing.find(b=>b.project===project);
        if(!options)throw new Error('unavailable');
        const {price,instructions,checkout:url}=options;
        get('.price').hidden=!price;
        get('.price').textContent=t.price+' · '+price;
        get('.instructions').textContent=instructions || (!url?t.manual:'');
        checkout.hidden=!url;
        if(url) {
          const provider = new URL(url);
          if(provider.protocol!=='https:' || !['buy.stripe.com','www.paypal.com'].includes(provider.host))throw new Error('unavailable');
          checkout.href=url;
          checkout.textContent=t.pay+' · '+(provider.host==='buy.stripe.com'?'Stripe':'PayPal')+' ↗';
        }
        status.textContent=decision?t[decision]:t.ask;
        form.hidden=false;
        submit.textContent=decision==='pending'?t.supplement:decision?t.again:t.request;
        reference.required=decision==='pending';
        get<HTMLLabelElement>('label').textContent=decision==='pending'?t.pendingRef:t.ref;
        get('.reminder').hidden=!url && !decision;
        submit.disabled=false;
        if(changed && decision==='pending')feedback.textContent=t.saved;
      }
      box.hidden=false;
      refresh.hidden=decision!=='pending';
    } catch {
      if (controller.signal.aborted || home) return;
      clear();
      box.hidden=refresh.hidden=false;
      status.textContent=t.failed;
      refresh.textContent=t.retry;
    } finally {
      if (running===controller) changed=false;
    }
  }

  if(!home) {
    // Recheck an open reader without interrupting the current study or any draft request.
    window.setInterval(async ()=>{
      if (document.hidden || content.hidden || !running) return;
      const signal=running.signal;
      try {
        const {access}=await api<{access:Entry[]}>('access',AbortSignal.any([signal,AbortSignal.timeout(12000)]));
        if (access.some(item=>item.project===project && item.status==='approved')) return;
      } catch {
        if (signal.aborted) return;
      }
      if (!signal.aborted) void load();
    },30000);
    action.onclick=()=>{
      awaitingSignIn=true;
      document.querySelector<HTMLButtonElement>('.account-trigger')?.click();
    };
    refresh.onclick=()=>void load();
    form.onsubmit=async event=>{
      event.preventDefault();
      if (submit.disabled || form.hidden) return;
      const note=reference.value.trim();
      if (decision==='pending' && !note) { reference.focus();return; }
      const editing=decision==='pending';
      const signal=running!.signal;
      submit.disabled=true;
      feedback.textContent='';
      try {
        await api(editing?'reference':'request',AbortSignal.any([signal,AbortSignal.timeout(18000)]),{project,note});
        changed=editing;
        await load();
      } catch (error) {
        if (signal.aborted) return;
        if(error instanceof Error && ['conflict','unauthorized','forbidden'].includes(error.message))return load();
        feedback.textContent=t.requestFailed;
        submit.disabled=false;
      }
    };
    document.querySelector('#account')?.addEventListener('close',()=>{awaitingSignIn=false;});
  }
  document.addEventListener('rb:access-changed',load);
  window.addEventListener('pagehide',()=>{running?.abort();clear();});
  window.addEventListener('pageshow',event=>{if(event.persisted)void load();});
  document.addEventListener('visibilitychange',()=>{
    if(document.hidden && decision==='approved') {running?.abort();clear();}
    else if(!document.hidden && (home || form.hidden || !reference.value)) void load();
  });
  void load();
}
