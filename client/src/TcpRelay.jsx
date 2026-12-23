import React, { useRef, useState } from 'react';
import { uiText as t } from './language.jsx';
import { api } from './api.js';

const labels = {
  listenTimeout: "监听等待超时",
  visibility: "候选可见性未确认",
  dial: "正在拨号",
  authenticate: "正在验证对端身份",
  sync: "等待同时打开",
  listen: "正在监听",
  unknown: "对端未回报可见性",
  expired: "可见性已过期",
  none: "对端无可用地址族",
  both: "对端可见双栈",
  ipv4: "对端可见 IPv4",
  ipv6: "对端可见 IPv6",
  stunWait: "正在查询 TCP STUN 服务",
  eof: "映射服务已关闭连接，正在退避",
  stunDown: "TCP STUN 服务不可用或响应无效",
  stunPeer: "等待对方的 TCP 映射",
  mapAuth: "打洞已连接但身份认证失败",
  observer: "缺少双方可达的新版授权中转",
  observing: "等待双方确认映射",
  observed: "已观测映射，等待直连认证",
  mapInvalid: "映射地址不可用",
  mapChanged: "映射改变，正在重新协商",
  mapBind: "无法复用源端口",
  mapFailed: "映射直连未成功，正在退避",

  "capacity":"设备数量已达上限", "remote":"等待对端开启直连", "ready":"已认证直连",
  "manual": "请先关闭另一种中转监听模式",
  "signal": "等待加密信令",
  "off": "已关闭",
  "starting": "正在启动监听",
  "listening": "正在监听",
  "connected": "已连接中转",
  "connecting": "正在连接中转",
  "invalid": "请检查地址和端口",
  "permission": "请检查成员与中转权限",
  "address": "请使用组网以外的地址",
  "save": "连接设置保存失败",
  "bind": "监听失败，请检查本机地址与端口占用",
  "connect": "无法连接，正在重试",
  "handshake": "认证或版本协商失败，正在重试",
  "lost": "连接中断，正在重试",
  "offline": "等待组网连接",
  "environment": "环境变量优先，移除后重启生效"
};
function tcpValid(ip, port) {
  const parts = ip.split('.');
  return parts.length === 4 && parts.every(p => /^(0|[1-9]\d{0,2})$/.test(p) && +p <= 255)
    && +parts[0] > 0 && +parts[0] < 224 && /^\d{1,5}$/.test(port) && +port > 0 && +port <= 65535;
}

function ServerPicker({c, apply, disabled}) {
  const [draft,setDraft]=useState(null);
  const [message,setMessage]=useState('');
  const rows=c.servers || [];
  const selected=draft ?? rows.filter(x=>x.selected).map(x=>x.address);
  const count=mqtt=>rows.filter(x=>x.mqtt===mqtt && selected.includes(x.address)).length;
  const valid=count(true)>0 && count(true)<=4 && count(false)>0 && count(false)<=8;
  const input=useRef(null);
  const [source,setSource]=useState('');
  const [filename,setFilename]=useState('');
  const [paste,setPaste]=useState(false);
  async function chooseFile() {
    if (new URLSearchParams(location.search).get('shell')==='native' && window.showOpenFilePicker) {
      try {
        const [handle]=await window.showOpenFilePicker({
          multiple:false,types:[{description:'JSON',accept:{'application/json':['.json']}}]
        });
        await selectFile(await handle.getFile());
        return;
      } catch (e) {
        if (e.name==='AbortError') return;
        setMessage(t('请选择 JSON 候选清单'));
        setFallback(true);
        return;
      }
    }
    input.current.value='';
    input.current.click();
  }
  const [fallback,setFallback]=useState(false);
  async function selectFile(file) {
    if (!file) return;
    setMessage('');
    setFilename(file.name);
    setSource('');
    setPaste(false);
    try {
      if (file.size>32768) throw Error();
      setSource(await file.text());
    } catch { setMessage(t('无法读取文件，请选择不超过 32 KB 的 JSON 文件。')); }
  }
  async function importList() {
    try {
      if (new TextEncoder().encode(source).length>32768) throw Error();
      const data=JSON.parse(source.replace(/^\uFEFF/,''));
      if (![data.tcpStun,data.mqtt].every(x=>Array.isArray(x) && x.length && x.every(v=>typeof v==='string'))) throw Error();
      if (await apply({automatic:'importServers',value:{tcpStun:data.tcpStun,mqtt:data.mqtt}})) {
        setMessage(t('已合并候选列表，新增服务器默认不启用。'));
        setDraft(null);
        setSource('');
        setPaste(false);
      } else setMessage(t('导入失败，请检查服务器地址和端口。'));
    } catch { setMessage(t('候选文件无效，请选择 JSON 文件。')); }
  }
  return <details>
    <summary style={{cursor:'pointer',fontWeight:600}}>{t('服务器选择与评分')}</summary>
    <div style={{display:'grid',gap:10,paddingTop:12}}>
      <div style={{display:'flex',alignItems:'center',gap:10,flexWrap:'wrap'}}>
        <input hidden={!fallback} type="file" ref={input} onChange={e=>selectFile(e.target.files?.[0])}/>
        {!fallback && <button type="button" className="btn" onClick={chooseFile}>{t('选择文件')}</button>}
        <span style={{overflowWrap:'anywhere'}}>{filename || t('请选择 JSON 候选清单')}</span>
        <button type="button" className="btn" onClick={()=>{
          setPaste(!paste);setFilename('');setSource('');setMessage('');
        }}>{t(paste?'取消粘贴':'粘贴 JSON')}</button>
        <button type="button" className="btn btn-primary" disabled={!source || disabled || c.testing}
          onClick={importList}>{t('导入候选清单')}</button>
      </div>
      {paste && <textarea className="textarea" rows={5} aria-label="JSON" value={source}
        onChange={e=>{setSource(e.target.value);setMessage('');}}/>}
      {source && (disabled || c.testing) && <small>{t('请等待服务在线且测速结束后导入。')}</small>}
      {message && <small role="status">{message}</small>}
      {!!rows.length && <>
        <small>{t('测速会依次访问所有候选。评分结合本次运行的响应耗时和成功率，满分 100。')}</small>
        <div><button disabled={disabled || c.testing || c.cooldown} onClick={()=>apply({automatic:'measure'})}>
          {t(c.testing?'测速中…':c.cooldown?'请稍后再测':'全部测速')}</button></div>
        {[false,true].map(mqtt=><div key={String(mqtt)} style={{overflowX:'auto'}}>
          <b>{mqtt?'MQTT':'TCP STUN'} · {count(mqtt)}/{mqtt?4:8}</b>
          <table style={{width:'100%',textAlign:'left',fontVariantNumeric:'tabular-nums'}}>
            <thead><tr>{['服务器','评分','耗时','成功/尝试','状态'].map(x=><th key={x}>{t(x)}</th>)}</tr></thead>
            <tbody>{rows.filter(x=>x.mqtt===mqtt).sort((a,b)=>(b.score??-1)-(a.score??-1)).map(x=>
              <tr key={x.address}>
                <td><label><input type="checkbox" checked={selected.includes(x.address)} disabled={disabled}
                  onChange={e=>setDraft(e.target.checked?[...selected,x.address]:selected.filter(v=>v!==x.address))}/> {x.address}</label></td>
                <td>{x.score??t('待测')}</td><td>{x.ms?x.ms+' ms':'—'}</td><td>{x.successes}/{x.attempts}</td>
                <td>{x.connected?t('已连接'):x.active?t('已启用'):'—'}</td>
              </tr>)}</tbody>
          </table>
        </div>)}
        <small>{t('各选至少一台。TCP STUN 保存后生效，MQTT 重启后生效，两端需保留共同的 MQTT 服务器。')}</small>
        {c.stunOverride && <small>{t('当前 TCP STUN 由环境变量指定。')}</small>}
        {rows.some(x=>x.selected!==x.active) && <b>{t('已保存，等待重启')}</b>}
        <div><button disabled={disabled || !draft || !valid} onClick={async()=>{
          if (await apply({automatic:'servers',value:selected})) setDraft(null);
        }}>{t('保存服务器选择')}</button></div>
      </>}
    </div>
  </details>;
}

export default function TcpRelay({ config, online, refresh }) {
  const [draft, setDraft] = useState(null);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const c = config || { mode: 'off', relays: [] };
  const locked = !online || !config || c.environment || busy;
  const options = c.relays;
  const [target,setTarget] = useState('');
  const details=x=>[x.serviceClosed?'eof':null,x.visibility,x.lastHostFailure].filter(k=>k && k!==x.reason && k!==x.state && labels[k]).map(k=>' · '+t(labels[k])).join('');
  const test=c.trial;
  const peers=c.direct?.peers || [];
  const trialReason=test?.state==='connecting'?(labels[test.phase] || '正在连接直连端口'):labels[test?.state];
  const edit = (mode, enabled) => {
    setError('');
    if (!enabled && c.mode === mode) return apply({ mode: 'off' });
    setDraft(enabled ? { mode, ip: c.ip || '', port: c.port || '', key: c.key || '' } : null);
  };
  const apply = async request => {
    if (request.trial===undefined && !request.automatic && request.mode !== 'off' && !tcpValid(request.ip, request.port)) return setError('invalid');
    setBusy(true);
    try {
      const res = await api.setTcpRelay(request.automatic || request.trial!==undefined ? request : { ...request, port: Number(request.port || 0) });
      if (!res.ok) return setError(res.error || 'save');
      setDraft(null);
      setError('');
      await refresh();
      return true;
    } catch { setError('save'); }
    finally { setBusy(false); }
  };
  const field = name => ({ value: draft[name], disabled: locked,
    onChange: e => setDraft({ ...draft, [name]: e.target.value }) });
  return <section className="card" style={{ padding: 22, marginTop: 16, display: 'grid', gap: 14 }}>
    <fieldset disabled={!online || !config || busy} style={{border:0,padding:0,margin:0}}>
      <legend style={{fontWeight:600}}>{t('直连选路')}</legend>
      <div style={{display:'flex',flexWrap:'wrap',gap:16,margin:'10px 0'}}>
        {Object.entries({smart:'智能择优',tcp:'TCP 优先',udp:'UDP 优先'}).map(([value,label])=>
          <label key={value}><input type="radio" name="transportPreference" value={value}
            checked={(c.preference || 'smart')===value} onChange={()=>apply({automatic:'preference',value})}/> {t(label)}</label>)}
      </div>
      <small>{t('智能模式选择平均延迟更低的直连，延迟相同优先 TCP。首选线路不可用时自动回退。')}</small>
      {!c.autoDirect && <div><small>{t('要自动建立 TCP 备用线路，请在两端开启自动 TCP 直连。')}</small></div>}
    </fieldset>
    <ServerPicker c={c} apply={apply} disabled={!online || !config || busy}/>
    {test && <div style={{display:'grid',gap:10,padding:16,border:'1px solid var(--border)',borderRadius:12}}>
      <strong>{t('强制 TCP 直连测试')}</strong>
      {test.key ? <>
        <b role="status">{peers.find(p=>p.key===test.key)?.name || test.key.slice(0,8)} · {test.seconds} {t('秒后恢复自动选路')}</b>
        <span>{test.path || t('未建立直连')} · {t(trialReason || '等待加密信令')}{!test.path && details(test)} · {t('已排队')} {test.packets}</span>
        <button className="btn" disabled={busy} onClick={()=>apply({trial:false})}>{t('立即结束')}</button>
      </> : <>
        <small>{t('仅限本机发往所选设备的流量。直连失败将中断目标业务，失败时不会回退。测试不会开启监听。请在对端启用自动 TCP 直连。')} 60 {t('秒后恢复自动选路')}</small>
        <select aria-label={t('选择目标设备')} value={target} onChange={e=>setTarget(e.target.value)}>
          <option value="">{t(peers.length?'选择目标设备':'当前无可用设备')}</option>
          {peers.map(p=><option key={p.key} value={p.key}>{p.name} · {p.key.slice(0,8)}</option>)}
        </select>
        <button className="btn" disabled={!online || busy || !peers.some(p=>p.key===target)}
          onClick={()=>apply({trial:true,key:target,consent:true})}>{t('开始测试')}</button>
      </>}
    </div>}
    {typeof c.autoDirect === 'boolean' && <>
      <strong>{t('自动连接')}</strong>
      {['direct','relay','provide'].map((key,i) => {
        const enabled = [c.autoDirect,c.autoRelay,c.autoProvide][i];
        if (i === 2 && !enabled && !c.canListen) return null;
        const title = [t('自动 TCP 直连'),t('自动使用 TCP 中转'),t('提供 TCP 中转并自动监听')][i];
        return <label key={key} style={{display:'flex',justifyContent:'space-between'}}>
          {title}
          <input className="status-switch" type="checkbox" role="switch" checked={!!enabled}
            disabled={i === 0 ? !online || busy : locked} onChange={() => {
              if (i === 2 && !enabled && !window.confirm(t('允许已授权成员通过本机监听端口中转流量？'))) return;
              apply({automatic:key,enabled:!enabled,consent:i===2 && !enabled});
            }}/>
        </label>;
      })}
      <small>{t('桌面直连会临时监听自动分配的端口。无共同中转时将向外部 TCP STUN 服务查询映射。观测成功不代表直连成功。无法保证跨地址转换直连。')}</small>
      {(c.autoDirect || c.autoRelay || c.autoProvide) && <small role="status">
        {t('已认证直连')} {c.autoConnections || 0} · {t('已连接中转')} {c.autoRelays || 0}
        {c.autoListening && ' · ' + t(labels.listening)}
        {c.autoRelayError && ' · ' + t(labels[c.autoRelayError] || c.autoRelayError)}
        {c.autoError && ' · ' + t(labels[c.autoError] || c.autoError)}
      </small>}
      {c.autoIssues?.map((issue,i)=><small key={i}>{issue.name} · {t(labels[issue.reason] || issue.reason)}{details(issue)}</small>)}
      <strong>{t('高级手动配置')}</strong>
    </>}
    {c.direct && <Direct config={c.direct} locked={!online || busy} refresh={refresh} />}
    <strong>TCP · {t('单节点中转')}</strong>
    <p role="status">{!online ? t('守护进程离线') : !config ? t('请更新组网内核')
      : busy ? t('正在保存') : t(labels[c.state] || labels.off)}
      {online && config && c.ip && <> · {c.ip}:{c.port}</>}
      {online && c.state === 'listening' && <> · {t('已认证连接')} {c.connections}</>}
    </p>
    {c.environment && <p>{t(labels.environment)}</p>}
    {['client','listen'].map(mode => {
      const server = mode === 'listen';
      const on = c.mode === mode;
      const editing = draft?.mode === mode;
      const blocked = locked || (!on && (c.mode !== 'off' || (draft && !editing) ||
        (server ? !c.canListen : !options.length)));
      return <div key={mode} style={{ display: 'grid', gap: 10 }}>
        <label style={{ display:'flex', justifyContent:'space-between' }}>
          {t(server ? '提供中转并监听本机端口' : '使用中转')}
          <input data-manual="" className="status-switch" type="checkbox" role="switch"
            disabled={!!blocked} checked={on || editing} onChange={e => edit(mode,e.target.checked)} />
        </label>
        {!server && on && <span>{options.find(r => r.key === c.key)?.name || c.key?.slice(0,12)}</span>}
        {on && !editing && !locked && <button className="btn" onClick={() => edit(mode,true)}>{t('修改配置')}</button>}
        {!on && (server ? !c.canListen : !options.length) &&
          <small>{t(server ? '需先开启本机中转并获得网络授权' : '没有已授权的中转节点')}</small>}
        {editing && <form style={{ display:'grid', gap: 12 }} onSubmit={e => { e.preventDefault(); apply(draft); }}>
          {!server && <label>{t('中转节点')} <select required {...field('key')}>
            <option value="">{t('请选择节点')}</option>
            {options.map(r => <option key={r.key} value={r.key}>{r.name} · {r.vip} · {r.key.slice(0,8)}</option>)}
          </select></label>}
          <label>{t(server ? '本机监听地址' : '中转地址')} IPv4 <input required placeholder="192.0.2.10" {...field('ip')} /></label>
          <label>{t('端口')} <input required inputMode="numeric" placeholder="45690" {...field('port')} /></label>
          {server && <label><input type="checkbox" required checked={!!draft.consent}
            onChange={e => setDraft({...draft,consent:e.target.checked})} /> {t('我同意在指定地址接受中转连接')}</label>}
          <div><button type="submit" disabled={locked} className="btn btn-primary">{t('保存并启用')}</button>
            <button type="button" className="btn" disabled={busy} onClick={() => { setDraft(null); setError(''); }}>{t('取消')}</button></div>
        </form>}
      </div>;
    })}
    {error && <p role="alert">{t(labels[error] || labels.save)}</p>}
    <p className="page-subtitle">{t('两端都须能访问同一中转地址和端口。保存后立即生效，关闭后恢复原有路径。')}</p>
  </section>;
}

function Direct({config:c,locked,refresh}) {
  const [mode,setMode]=useState('dial');
  const [editing,edit]=useState(false);
  const [error,fail]=useState('');
  const [busy,lock]=useState(false);
  const roles={dial:'连接对端',accept:'监听本机地址',sim:'同时打开'};
  const [,key,ip,port,local]=c.candidate?.split('|') || [];
  async function apply(request) {
    lock(true);
    try {
      const res=await api.setTcpRelay({...request,direct:true});
      if (!res.ok) return fail(res.error || 'save');
      edit(false); fail(''); await refresh();
    } catch { fail('save'); } finally { lock(false); }
  }
  return <div style={{display:'grid',gap:10}}>
    <strong>TCP · {t('直连')} IPv4 / IPv6</strong>
    <p>{t(roles[c.mode] || labels.off)} {ip && <>{ip} · {port} · {t(c.state==='ready'?'已认证':c.state==='starting'?'连接中':labels[c.state] || '')}</>}</p>
    {!editing && <div><button className="btn" disabled={locked||busy||!c.peers.length}
      onClick={()=>{setMode(c.mode==='off'?'dial':c.mode);edit(true);}}>{t('配置直连')}</button>
      {c.mode!=='off' && <button className="btn" disabled={locked||busy} onClick={()=>apply({mode:'off'})}>{t('关闭直连')}</button>}</div>}
    {editing && <form style={{display:'grid',gap:10}} onSubmit={e=>{
      e.preventDefault();
      const f=Object.fromEntries(new FormData(e.currentTarget));
      apply({...f,mode,port:Number(f.port),local:Number(f.local||0),consent:f.consent==='on'});
    }}>
      <select value={mode} onChange={e=>setMode(e.target.value)}>{Object.entries(roles).map(([v,l])=><option key={v} value={v}>{t(l)}</option>)}</select>
      <select name="key" required defaultValue={key||''}><option value="">{t('请选择节点')}</option>
        {c.peers.map(p=><option value={p.key} key={p.key}>{p.name} · {p.key.slice(0,8)}</option>)}</select>
      <label>{t(mode==='accept'?'本机监听地址':'对端地址')} <input name="ip" required defaultValue={ip} /></label>
      <label>{t('端口')} <input name="port" type="number" min="1" max="65535" required defaultValue={port}/></label>
      {mode==='sim' && <label>{t('本机源端口')} <input name="local" type="number" min="1" max="65535" required defaultValue={+local||''}/></label>}
      {mode==='accept' && <label><input type="checkbox" required name="consent"/> {t('允许在指定地址监听')}</label>}
      <small>{t('同时打开需要双方同步尝试。请使用独立的 TCP 端口。')}</small>
      <div><button className="btn btn-primary" disabled={locked||busy}>{t('保存并启用')}</button>
      <button className="btn" type="button" disabled={busy} onClick={()=>edit(false)}>{t('取消')}</button></div>
    </form>}
    {error && <p role="alert">{t(labels[error]||labels.save)}</p>}
  </div>;
}
