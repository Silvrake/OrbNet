import React, { useState } from 'react';
import { uiText as t } from './language.jsx';
import { api } from './api.js';

const labels = {
  "off": "已关闭",
  "starting": "正在启动监听",
  "listening": "正在监听",
  "connected": "已连接中转",
  "connecting": "正在连接中转",
  "invalid": "请检查地址和端口",
  "permission": "请检查成员与中转权限",
  "address": "请使用组网以外的地址",
  "save": "实验设置保存失败",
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

export default function TcpRelay({ config, online, refresh }) {
  const [draft, setDraft] = useState(null);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const c = config || { mode: 'off', relays: [] };
  const locked = !online || !config || c.environment || busy;
  const options = c.relays;
  const edit = (mode, enabled) => {
    setError('');
    if (!enabled && c.mode === mode) return apply({ mode: 'off' });
    setDraft(enabled ? { mode, ip: c.ip || '', port: c.port || '', key: c.key || '' } : null);
  };
  const apply = async request => {
    if (request.mode !== 'off' && !tcpValid(request.ip, request.port)) return setError('invalid');
    setBusy(true);
    try {
      const res = await api.setTcpRelay({ ...request, port: Number(request.port || 0) });
      if (!res.ok) return setError(res.error || 'save');
      setDraft(null);
      setError('');
      await refresh();
    } catch { setError('save'); }
    finally { setBusy(false); }
  };
  const field = name => ({ value: draft[name], disabled: locked,
    onChange: e => setDraft({ ...draft, [name]: e.target.value }) });
  return <section className="card" style={{ padding: 22, marginTop: 16, display: 'grid', gap: 14 }}>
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
          <input className="status-switch" type="checkbox" role="switch"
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
