import './topology.js';

function DeviceTopology({members, children}) {
  const [list, setList] = useState(() => localStorage.getItem('orbnet.devices.view') === 'list');
  const choose = value => {
    localStorage.setItem('orbnet.devices.view', value ? 'list' : 'graph');
    setList(value);
  };
  const ref = useRef(null);
  useEffect(() => {
    const host = ref.current;
    if (!host) return;
    const draw = () => window.OrbTopology(host, members, members.find(p => p.is_self)?.node_id4);
    const clear = e => { if (e.key === 'Escape') host.otClear(); };
    draw();
    const observer = new ResizeObserver(draw);
    observer.observe(host);
    window.addEventListener('keydown', clear);
    return () => { observer.disconnect(); window.removeEventListener('keydown', clear); };
  }, [members, list]);
  const en = document.documentElement.lang === 'en';
  return <>
    <div className="mode-tabs">
      <button className={'mode-tab '+(!list?'active':'')} onClick={()=>choose(false)}>{en?'Topology':'拓扑图'}</button>
      <button className={'mode-tab '+(list?'active':'')} onClick={()=>choose(true)}>{en?'List':'列表'}</button>
    </div>
    {list ? children : <div key="topology" ref={ref} style={{minWidth:0}}/>}
  </>;
}

import TcpRelay from './TcpRelay.jsx';
import { uiText, LanguagePicker } from './language.jsx';
import React, { useState, useEffect, useCallback, useRef } from 'react';
import {
  LayoutDashboard,
  Laptop,
  Network,
  ShieldCheck,
  ScrollText,
  FlaskConical,
  PlusCircle,
  KeyRound,
  Copy,
  RefreshCw,
  Activity,
  Trash2,
  CheckCircle2,
  AlertTriangle,
  Sliders,
  LogOut,
  Radio,
  ArrowUpDown,
  Globe,
  FileCode2,
  Zap,
  Upload,
  ClipboardPaste,
  Link2,
  FolderOpen,
  Edit3,
  FilePlus2
} from 'lucide-react';
import logo from './orbnet.svg';
import { api, getIpcPort, setIpcPort, macConsole } from './api.js';

function formatBytes(bytes) {
  const n = Number(bytes || 0);
  if (n < 1024) return `${n} B`;
  if (n < 1024 * 1024) return `${(n / 1024).toFixed(1)} KB`;
  if (n < 1024 * 1024 * 1024) return `${(n / (1024 * 1024)).toFixed(2)} MB`;
  return `${(n / (1024 * 1024 * 1024)).toFixed(2)} GB`;
}

function linkBadge(m) {
  if (m.is_self) return <span className="pill pill-purple">{uiText("本机节点")}</span>;
  if (m.tcp_path) return <span className="pill pill-green">{m.tcp_path} · {uiText("直连")}</span>;
  switch (m.link_mode) {
    case 'lan_direct':
      return <span className="pill pill-green">{uiText("局域网直连")}</span>;
    case 'wan_direct':
      return <span className="pill pill-cyan">{m.endpoint?.startsWith('[') ? uiText('IPv6 直连') : uiText('公网打洞直连')}</span>;
    case 'direct_unknown':
      return <span className="pill pill-cyan">{uiText("直连（路径未确认）")}</span>;
    case 'relayed':
      return (
        <span className="pill pill-amber">
          {uiText("经")} {m.route?.complete && m.route.state === 'active' ? m.route.nodes.slice(1,-1).map(n=>n.name || n.vip).join(' → ') : '?'} {uiText("中转 (E2EE)")}
        </span>
      );
    default:
      return <span className="pill pill-muted">{uiText("离线")}</span>;
  }
}

export default function App() {
  const [tab, setTab] = useState('overview');
  const [status, setStatus] = useState(null);
  const [peersData, setPeersData] = useState({ members: [], routes: [], admins: [], enrollments: [] });
  const [logs, setLogs] = useState([]);
  const [debug, setDebug] = useState(null);
  const [experimentBusy, setExperimentBusy] = useState(false);
  const [debugBusy, setDebugBusy] = useState(false);
  const [debugOnly, setDebugOnly] = useState(false);
  const [logQuery, setLogQuery] = useState('');
  const visibleLogs = logs.filter(l => (!debugOnly || l.level === 'DEBUG') &&
    l.msg.toLowerCase().includes(logQuery.trim().toLowerCase()));
  const [daemonOnline, setDaemonOnline] = useState(false);
  const [meshConnectionBusy, setMeshConnectionBusy] = useState(false);
  const [ipcInput, setIpcInput] = useState(getIpcPort());
  const [toast, setToast] = useState('');

  // Clash states
  const [clashStatus, setClashStatus] = useState(null);
  const [clashProxies, setClashProxies] = useState({});
  const [clashConns, setClashConns] = useState([]);
  const [delays, setDelays] = useState({});
  const [testingGroup, setTestingGroup] = useState('');
  const [quickUrlInput, setQuickUrlInput] = useState('');
  const [importBusy, setImportBusy] = useState(false);
  const [isDraggingFile, setIsDraggingFile] = useState(false);
  const [runtimeYaml, setRuntimeYaml] = useState('');
  const [showRuntimePreview, setShowRuntimePreview] = useState(false);

  // Clash Profile Modals (Remote Sub / Share Links / YAML Editor / Meta Settings)
  const fileInputRef = useRef(null);
  const [subModalOpen, setSubModalOpen] = useState(false);
  const [subForm, setSubForm] = useState({
    name: '',
    url: '',
    user_agent: 'clash-verge/v2.0.2 mihomo/1.19.35',
    update_interval_min: 360,
    use_proxy_for_sub: false
  });
  const [linksModalOpen, setLinksModalOpen] = useState(false);
  const [linksForm, setLinksForm] = useState({ name: '', content: '' });
  const [yamlEditorModal, setYamlEditorModal] = useState(null); // { id, name, yaml }
  const [metaModal, setMetaModal] = useState(null); // profile object for editing properties
  const [refreshingId, setRefreshingId] = useState('');

  // Onboarding wizard states
  const [createForm, setCreateForm] = useState({
    network_name: uiText('OrbNet 办公组网'),
    device_name: '',
    virtual_cidr: '100.96.0.0/16',
    enable_relay: true
  });
  const [joinForm, setJoinForm] = useState({ invite_code: '', device_name: '' });
  const [recoveryModal, setRecoveryModal] = useState('');

  // Capabilities form
  const [capsForm, setCapsForm] = useState({
    relay_on: false,
    max_mbps: 20,
    max_pairs: 16,
    subnets: []
  });
  const [newSubnet, setNewSubnet] = useState({ cidr: '', map: '' });
  const [capsDirty, setCapsDirty] = useState(false);

  // Admin forms
  const [inviteForm, setInviteForm] = useState({
    name: '',
    vip: '',
    max_uses: 1,
    valid_hours: 24,
    require_approval: false
  });
  const [generatedInvite, setGeneratedInvite] = useState('');
  const [editingMember, setEditingMember] = useState(null);
  const [newRule, setNewRule] = useState({ allow: false, src: '*', proto: 'tcp', port_start: 22, port_end: 22 });
  const [adminMgr, setAdminMgr] = useState({ admin_pk: '', name: '', recovery_code: '' });
  const [myCandidateAdminPk, setMyCandidateAdminPk] = useState('');

  const notify = (msg) => {
    setToast(msg);
    setTimeout(() => setToast(''), 3400);
  };

  const clashRequest = useRef(0);
  const refreshAll = useCallback(async () => {
    const request = ++clashRequest.current;
    try {
      const st = await api.getStatus();
      setStatus(st);
      setDaemonOnline(true);
      if (!createForm.device_name && st.device_name) {
        setCreateForm((prev) => ({ ...prev, device_name: st.device_name }));
        setJoinForm((prev) => ({ ...prev, device_name: st.device_name }));
      }
      if (st.joined) {
        const pd = await api.getPeers();
        setPeersData(pd);
      } else setPeersData({members: [], routes: [], admins: [], enrollments: []});

      const cst = await api.getClashStatus();
      if (request !== clashRequest.current) return;
      setClashStatus(cst);

      if (tab === 'clash' && cst?.running) {
        const [px, cn] = await Promise.all([api.getClashProxies(), api.getClashConnections()]);
        if (request !== clashRequest.current) return;
        setClashProxies(px.proxies || {});
        setClashConns(cn.connections || []);
      } else {
        setClashConns([]);
        setClashProxies({});
      }
      if (tab === 'logs') {
        const lg = await api.getLogs();
        if (request !== clashRequest.current) return;
        setDebug(typeof lg.debug === 'boolean' ? {
          enabled: lg.debug, until: lg.debug_until_ms, persistent: lg.debug_persistent
        } : null);
        setLogs(lg.logs || []);
      }
    } catch (_) {
      if (request !== clashRequest.current) return;
      setClashStatus(null);
      setClashProxies({});
      setClashConns([]);
      setDaemonOnline(false);
    }
  }, [tab, createForm.device_name]);

  useEffect(() => {
    let timer;
    let cancelled = false;
    const poll = async () => {
      await refreshAll();
      if (!cancelled) timer = setTimeout(poll, 1600);
    };
    poll();
    return () => {
      cancelled = true;
      ++clashRequest.current;
      clearTimeout(timer);
    };
  }, [refreshAll]);

  // Keep the caps form in sync with the daemon (cert approvals, admin edits) unless the user has unsaved edits
  const capsSnapshot = status?.caps ? JSON.stringify(status.caps) : '';
  useEffect(() => {
    if (status && status.caps && !capsDirty) {
      setCapsForm({
        relay_on: !!status.caps.relay?.on,
        max_mbps: status.caps.relay?.max_mbps || 20,
        max_pairs: status.caps.relay?.max_pairs || 16,
        subnets: status.caps.gateway || []
      });
    }
  }, [capsSnapshot, capsDirty, status?.joined, status?.network?.net_id]);

  useEffect(() => {
    if (tab === 'profiles' && daemonOnline && showRuntimePreview) {
      api.getClashProfile().then((res) => {
        setRuntimeYaml(res.runtime_yaml || '');
      }).catch(() => {});
    }
  }, [tab, daemonOnline, showRuntimePreview, clashStatus?.active_profile_id]);

  const copyText = (text, label = uiText('已复制到剪贴板')) => {
    navigator.clipboard.writeText(text);
    notify(label);
  };

  const changeAlternate = async enabled => {
    setExperimentBusy(true);
    try {
      const result = await api.setAlternate(enabled);
      if (!result.ok) throw new Error();
      await refreshAll();
    } catch {
      notify(uiText('实验设置保存失败'));
    } finally {
      setExperimentBusy(false);
    }
  };

  const changeDebug = async (enabled, persistent) => {
    setDebugBusy(true);
    try {
      const result = await api.setDebug(enabled, persistent);
      if (!result.ok) throw new Error(result.error || uiText('设置失败'));
      await refreshAll();
    } catch (err) { notify(`${uiText("切换 Debug 失败，")}${err.message}`); }
    finally { setDebugBusy(false); }
  };

  const handleCreateNetwork = async (e) => {
    e.preventDefault();
    try {
      const res = await api.createNetwork(createForm);
      if (res.ok) {
        setRecoveryModal(res.recovery_code || '');
        notify(macConsole ? uiText('去中心化组网已创建') : uiText('去中心化组网已创建，Clash 分流绕过规则已自动同步'));
        refreshAll();
      } else {
        notify(res.error || uiText('创建组网失败'));
      }
    } catch (err) {
      notify(`${uiText("创建失败: ")}${err.message}`);
    }
  };

  const handleJoinNetwork = async (e) => {
    e.preventDefault();
    if (!joinForm.invite_code.trim()) {
      notify(uiText('请粘贴 orbnet2- 邀请码'));
      return;
    }
    try {
      const res = await api.joinNetwork(joinForm);
      if (res.ok) {
        setJoinForm((p) => ({ ...p, invite_code: '' }));
        notify(uiText('邀请码验证通过，正在与联系人节点打洞同步...'));
        refreshAll();
      } else {
        notify(res.error || uiText('入网失败'));
      }
    } catch (err) {
      notify(`${uiText("入网失败: ")}${err.message}`);
    }
  };

  const saveCaps = async (form) => {
    try {
      const res = await api.updateCaps({
        relay_on: !!form.relay_on,
        max_mbps: Number(form.max_mbps) || 20,
        max_pairs: Number(form.max_pairs) || 16,
        subnets: (form.subnets || []).map((s) => ({ cidr: s.cidr, map: s.map || '' }))
      });
      if (res.ok) {
        setCapsDirty(false);
        if (status?.is_admin || !res.pending_sync) {
          notify(macConsole ? uiText('本机能力与网段已签名生效') : uiText('本机能力与网段已签名生效，并已同步到 Clash 绕过列表'));
        } else {
          notify(uiText('已提交变更，等待在线管理员签名（网段需管理员审核后生效）'));
        }
        refreshAll();
        return true;
      }
      notify(res.error || uiText('保存失败'));
    } catch (err) {
      notify(`${uiText("保存失败: ")}${err.message}`);
    }
    return false;
  };

  const handleSaveCaps = () => saveCaps(capsForm);

  const parseCidr = (str) => {
    const m = /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})\/(\d{1,2})$/.exec(String(str).trim());
    if (!m) return null;
    const oct = m.slice(1, 5).map(Number);
    const plen = Number(m[5]);
    if (oct.some((o) => o > 255) || plen > 32) return null;
    return { plen };
  };

  const handleAddLocalSubnet = async () => {
    const cidr = newSubnet.cidr.trim();
    const map = newSubnet.map.trim();
    if (!cidr) return;
    const rc = parseCidr(cidr);
    if (!rc) {
      notify(uiText('原网段格式无效，应为 如 192.168.1.0/24'));
      return;
    }
    if (map) {
      const mc = parseCidr(map);
      if (!mc) {
        notify(uiText('映射网段格式无效，应为 如 100.81.1.0/24'));
        return;
      }
      if (mc.plen !== rc.plen) {
        notify(`${uiText("映射网段前缀长度必须与原网段一致 (/")}${rc.plen}${uiText(")，NETMAP 为 1:1 地址映射")}`);
        return;
      }
    }
    const next = { ...capsForm, subnets: [...capsForm.subnets, { cidr, map, state: 'pending_sign' }] };
    setCapsForm(next);
    if (await saveCaps(next)) setNewSubnet({ cidr: '', map: '' });
  };

  const handleRemoveLocalSubnet = async (idx) => {
    const next = { ...capsForm, subnets: capsForm.subnets.filter((_, i) => i !== idx) };
    setCapsForm(next);
    await saveCaps(next);
  };

  const handleReviewSubnet = async (m, idx, approve) => {
    const subnets = (m.subnets || [])
      .map((s, i) => (i === idx ? (approve ? { ...s, approved: true } : null) : s))
      .filter(Boolean);
    const res = await api.updateMember({ node_pk: m.node_pk, name: m.name, rules: m.rules, subnets });
    if (res.ok) {
      notify(approve ? `${uiText("已批准 ")}${m.name}${uiText(" 的网段 ")}${m.subnets[idx].cidr}` : `${uiText("已拒绝并移除 ")}${m.name}${uiText(" 的网段 ")}${m.subnets[idx].cidr}`);
      refreshAll();
    } else {
      notify(uiText('审核操作失败'));
    }
  };

  const handleGenerateInvite = async (e) => {
    e.preventDefault();
    try {
      const res = await api.createInvite({
        ...inviteForm,
        max_uses: Number(inviteForm.max_uses) || 1,
        valid_hours: Number(inviteForm.valid_hours) || 24
      });
      if (res.ok) {
        setGeneratedInvite(res.invite_code);
        notify(uiText('邀请码已生成，包含预签入网许可'));
        refreshAll();
      } else {
        notify(res.error || uiText('生成失败'));
      }
    } catch (err) {
      notify(`${uiText("生成失败: ")}${err.message}`);
    }
  };

  const handlePing = async (m) => {
    try {
      await api.pingPeer(m.node_pk, m.vip);
      notify(`${uiText("已向 ")}${m.name} (${m.vip}${uiText(") 发送加密隧道探测包")}`);
      setTimeout(refreshAll, 300);
    } catch (err) {
      notify(`${uiText("探测失败: ")}${err.message}`);
    }
  };

  const handleKick = async (m) => {
    if (!window.confirm(`${uiText("确定踢出设备 \"")}${m.name}" (${m.vip}${uiText(") 吗？\n踢出后将立即吊销其证书并向全网轮换网络密钥 K_net。")}`)) {
      return;
    }
    const res = await api.kickMember(m.node_pk, 'removed from OrbNet console');
    if (res.ok) {
      notify(`${uiText("已吊销 ")}${m.name}${uiText(" 并完成全网 K_net 密钥轮换")}`);
      refreshAll();
    } else {
      notify(uiText('踢出失败'));
    }
  };

  const handleSaveMemberRules = async () => {
    if (!editingMember) return;
    const res = await api.updateMember({
      node_pk: editingMember.node_pk,
      name: editingMember.name,
      rules: editingMember.rules,
      subnets: editingMember.subnets
    });
    if (res.ok) {
      notify(`${uiText("已签名并发布 ")}${editingMember.name}${uiText(" 的最新成员证书")}`);
      setEditingMember(null);
      refreshAll();
    } else {
      notify(uiText('更新成员证书失败'));
    }
  };

  const handleMeshConnection = async () => {
    setMeshConnectionBusy(true);
    try {
      const res = await api.setMeshConnected(!!status.mesh_paused);
      if (!res.ok) throw new Error(res.error || uiText('组网连接状态未更新'));
      await refreshAll();
      notify(res.mesh_paused ? uiText('组网已断开，Clash 保持当前状态') : uiText('组网已开始重连'));
    } catch (err) {
      notify(err.message);
    } finally {
      setMeshConnectionBusy(false);
    }
  };

  // ==================== CLASH & 6-IN-1 IMPORT HANDLERS ====================

  const handleGuardedTun = async () => {
    try {
      const res = await fetch('/native/guarded-tun', { method: 'POST' });
      if (!res.ok) throw new Error(res.status === 409 ? uiText('防回环助手正在运行') : uiText('无法启动防回环助手'));
      notify(uiText('请在 Windows 确认窗口中确认是否暂停出口网卡的 IPv4 转发'));
    } catch (err) {
      notify(err.message);
    }
  };

  const handleClashPatch = async (patch, successMsg) => {
    if (macConsole && patch.system_proxy &&
        !window.confirm(uiText('将当前网络服务的 HTTP、HTTPS 和 SOCKS 代理切换为 OrbNet。关闭代理或退出时恢复原设置，macOS 可能要求授权。继续吗？'))) return;
    try {
      const res = await api.updateClashSettings(patch);
      ++clashRequest.current;
      setClashStatus(res);
      if (res.ok) {
        if (successMsg) notify(successMsg);
        refreshAll();
      } else {
        notify(res.last_error || uiText('Clash 设置更新失败'));
      }
    } catch (err) {
      notify(`${uiText("Clash 操作失败: ")}${err.message}`);
    }
  };

  const handleSelectProxy = async (groupName, nodeName) => {
    try {
      const res = await api.selectClashProxy(groupName, nodeName);
      if (res.ok) {
        notify(`${groupName} → ${nodeName}`);
        const px = await api.getClashProxies();
        setClashProxies(px.proxies || {});
      }
    } catch (err) {
      notify(`${uiText("切换节点失败: ")}${err.message}`);
    }
  };

  const handleTestSingleDelay = async (nodeName, e) => {
    if (e) e.stopPropagation();
    setDelays((prev) => ({ ...prev, [nodeName]: '...' }));
    try {
      const res = await api.testClashDelay(nodeName);
      setDelays((prev) => ({ ...prev, [nodeName]: res.delay ? `${res.delay} ms` : uiText('超时') }));
    } catch (_) {
      setDelays((prev) => ({ ...prev, [nodeName]: uiText('超时') }));
    }
  };

  const handleTestGroupDelays = async (groupName, nodeNames) => {
    setTestingGroup(groupName);
    await Promise.all((nodeNames || []).slice(0, 18).map((n) => handleTestSingleDelay(n)));
    setTestingGroup('');
  };

  // 1. Local file picker & Drag-and-Drop importer (supports multiple .yaml/.yml/.txt/.conf files!)
  const importFilesList = async (fileList) => {
    const files = Array.from(fileList || []);
    if (files.length === 0) return;
    setImportBusy(true);
    let okCount = 0;
    let lastErr = '';
    for (let i = 0; i < files.length; i++) {
      const f = files[i];
      try {
        const baseName = f.name.replace(/\.(ya?ml|txt|conf)$/i, '') || f.name;
        const payload = !macConsole && f.path
          ? {
              kind: 'file',
              name: baseName,
              file_path: f.path,
              activate: i === files.length - 1
            }
          : {
              kind: 'file',
              name: baseName,
              content: await f.text(),
              activate: i === files.length - 1
            };
        const res = await api.importClashProfile(payload);
        if (res.ok) {
          okCount++;
          setClashStatus(res);
        } else {
          lastErr = res.error || uiText('格式无效');
        }
      } catch (err) {
        lastErr = err.message;
      }
    }
    setImportBusy(false);
    if (fileInputRef.current) fileInputRef.current.value = '';
    if (okCount > 0) {
      notify(`${uiText("成功导入 ")}${okCount}${uiText(" 个配置文件并自动注入组网绕过规则")}`);
      refreshAll();
    } else {
      notify(`${uiText("导入失败: ")}${lastErr}`);
    }
  };

  // 2. Smart Quick Bar Import (auto-detects http(s)://, clash://, YAML, Base64, or node share links!)
  const handleQuickSmartImport = async (e) => {
    e.preventDefault();
    const raw = quickUrlInput.trim();
    if (!raw) return;
    setImportBusy(true);
    try {
      const res = await api.importClashProfile({
        kind: 'smart',
        content: raw,
        activate: true
      });
      if (res.ok) {
        setQuickUrlInput('');
        setClashStatus(res);
        notify(uiText('导入成功，已切换为当前激活配置'));
        refreshAll();
      } else {
        notify(res.error || uiText('导入失败'));
      }
    } catch (err) {
      notify(`${uiText("导入失败: ")}${err.message}`);
    } finally {
      setImportBusy(false);
    }
  };

  // 3. One-Click Clipboard Smart Import
  const handleClipboardImport = async () => {
    try {
      const clip = (await navigator.clipboard.readText()).trim();
      if (!clip) {
        notify(uiText('剪贴板为空'));
        return;
      }
      setImportBusy(true);
      const res = await api.importClashProfile({
        kind: 'smart',
        content: clip,
        activate: true
      });
      if (res.ok) {
        setClashStatus(res);
        notify(uiText('已从剪贴板智能识别并导入配置'));
        refreshAll();
      } else {
        notify(res.error || uiText('剪贴板内容不是有效的订阅链接、YAML 或分享节点'));
      }
    } catch (err) {
      notify(`${uiText("读取剪贴板失败: ")}${err.message}`);
    } finally {
      setImportBusy(false);
    }
  };

  // 4. Advanced Remote Subscription / clash:// Modal Import
  const handleAdvancedSubSubmit = async (e) => {
    e.preventDefault();
    if (!subForm.url.trim()) return;
    setImportBusy(true);
    try {
      const res = await api.importClashProfile({
        kind: 'url',
        name: subForm.name.trim(),
        url: subForm.url.trim(),
        user_agent: subForm.user_agent,
        update_interval_min: Number(subForm.update_interval_min) || 0,
        use_proxy_for_sub: subForm.use_proxy_for_sub,
        activate: true
      });
      if (res.ok) {
        setClashStatus(res);
        setSubModalOpen(false);
        setSubForm((p) => ({ ...p, name: '', url: '' }));
        notify(uiText('远程订阅导入成功'));
        refreshAll();
      } else {
        notify(res.error || uiText('拉取订阅失败'));
      }
    } catch (err) {
      notify(`${uiText("拉取失败: ")}${err.message}`);
    } finally {
      setImportBusy(false);
    }
  };

  // 5. Batch Share Links / Base64 Converter Modal Import
  const handleShareLinksSubmit = async (e) => {
    e.preventDefault();
    if (!linksForm.content.trim()) return;
    setImportBusy(true);
    try {
      const res = await api.importClashProfile({
        kind: 'links',
        name: linksForm.name.trim() || uiText('分享节点组合'),
        content: linksForm.content.trim(),
        activate: true
      });
      if (res.ok) {
        setClashStatus(res);
        setLinksModalOpen(false);
        setLinksForm({ name: '', content: '' });
        notify(uiText('已离线转换分享链接为 Clash 配置并激活'));
        refreshAll();
      } else {
        notify(res.error || uiText('未能解析出有效节点'));
      }
    } catch (err) {
      notify(`${uiText("转换失败: ")}${err.message}`);
    } finally {
      setImportBusy(false);
    }
  };

  // 6. Create Blank Template Profile
  const handleCreateBlankProfile = async () => {
    const res = await api.importClashProfile({
      kind: 'blank',
      name: `${uiText("本地自定义配置 ")}${(clashStatus?.profiles?.length || 0) + 1}`,
      activate: false
    });
    if (res.ok) {
      setClashStatus(res);
      const pf = await api.getClashProfile(res.profile_id);
      setYamlEditorModal({
        id: res.profile_id,
        name: uiText('新建本地配置'),
        yaml: pf.user_yaml || ''
      });
    }
  };

  const handleOpenProfileEditor = async (p, e) => {
    if (e) e.stopPropagation();
    try {
      const pf = await api.getClashProfile(p.id);
      setYamlEditorModal({ id: p.id, name: p.name, yaml: pf.user_yaml || '' });
    } catch (err) {
      notify(`${uiText("读取配置失败: ")}${err.message}`);
    }
  };

  const handleSaveEditorModal = async () => {
    if (!yamlEditorModal) return;
    try {
      const res = await api.saveClashProfile(yamlEditorModal.id, yamlEditorModal.yaml);
      if (res.ok) {
        setYamlEditorModal(null);
        notify(uiText('配置已保存并自动热重载'));
        refreshAll();
      } else {
        notify(res.error || uiText('保存失败'));
      }
    } catch (err) {
      notify(`${uiText("保存失败: ")}${err.message}`);
    }
  };

  const pendingEnrollments = (peersData.enrollments || []).filter((e) => !e.promoted);
  const onlineCount = (peersData.members || []).filter((m) => m.online).length;
  const pendingSubnetCount = status?.network?.subnet_require_approval
    ? (peersData.members || []).reduce((n, m) => n + (m.subnets || []).filter((x) => !x.approved).length, 0)
    : 0;

  const proxyGroups = Object.values(clashProxies || {}).filter((p) => {
    if (!p || !Array.isArray(p.all)) return false;
    if (p.type === 'Selector' || p.type === 'URLTest' || p.type === 'Fallback') {
      if (p.name === 'GLOBAL' && clashStatus?.mode !== 'global') return false;
      return true;
    }
    return false;
  });

  return (
    <div className="app-shell">
      {/* Top Draggable Titlebar */}
      <header className="titlebar">
        <div className="titlebar-brand">
          <img className="brand-orb" src={logo} alt="" />
          <span>OrbNet Desktop</span>
          <span className="pill pill-muted" style={{ fontSize: 10.5, padding: '1px 7px' }}>
            v{status?.version || '2.2.12'} · {macConsole ? 'macOS' : 'Mesh + Clash'}
          </span>
        </div>
        <div className="titlebar-status">
          {daemonOnline ? (
            <>
              <span className={status?.mesh_paused ? 'pill pill-muted' : 'pill pill-green'}>
                {status?.mesh_paused ? uiText('组网已断开') : uiText('组网内核在线')}
              </span>
              {clashStatus?.running ? (
                <span className="pill pill-cyan">
                  Clash :{clashStatus.mixed_port}
                  {clashStatus.system_proxy ? uiText(' · 系统代理') : ''}
                  {clashStatus.tun_actual === 1 ? ' · TUN' : ''}
                </span>
              ) : (
                <span className="pill pill-muted">{uiText("Clash 未启用")}</span>
              )}
              {status?.joined && (
                <span className="mono" style={{ color: '#93c5fd' }}>
                  UDP :{status.direct_port}
                </span>
              )}
            </>
          ) : (
            <span className="pill pill-red">{uiText("未连接 orbnetd (127.0.0.1:")}{ipcInput})</span>
          )}
        </div>
      </header>

      <div className="main-body">
        {/* Clash-Verge Style Sidebar */}
        <aside className="sidebar">
          <div className="sidebar-profile">
            <div className="profile-net">
              {status?.joined ? status.network?.name || 'OrbNet Mesh' : uiText('尚未加入组网')}
            </div>
            <div className="profile-vip">
              {status?.joined ? status.vip || uiText('分配中...') : '0.0.0.0'}
            </div>
            <div className="profile-sub">
              {status?.mesh_paused ? uiText('组网已断开')
                : status?.joined && status.vip && status.tun_active === false
                ? uiText('虚拟网卡未启用')
                : clashStatus?.running
                ? `Clash ${clashStatus.mode.toUpperCase()}${uiText(" · 组网直连保护中")}`
                : status?.joined
                ? `${status.device_name} · ${status.is_admin ? uiText('管理员') : uiText('成员')}`
                : (uiText('无中心组网 · 内置 Clash 代理'))}
            </div>
          </div>

          <nav className="nav-list">
            <button
              className={`nav-item ${tab === 'overview' ? 'active' : ''}`}
              onClick={() => setTab('overview')}
            >
              <LayoutDashboard size={17} />
              <span>{uiText("概览面板")}</span>
            </button>

            <button
              className={`nav-item ${tab === 'devices' ? 'active' : ''}`}
              onClick={() => setTab('devices')}
            >
              <Laptop size={17} />
              <span>{uiText("组网设备")}</span>
              {status?.joined && (
                <span className="nav-badge">
                  {onlineCount}/{peersData.members.length}
                </span>
              )}
            </button>

            <button
              className={`nav-item ${tab === 'clash' ? 'active' : ''}`}
              onClick={() => setTab('clash')}
            >
              <Globe size={17} />
              <span>{uiText("Clash 代理")}</span>
              {clashStatus?.running && <span className="nav-badge">ON</span>}
            </button>

            <button
              className={`nav-item ${tab === 'profiles' ? 'active' : ''}`}
              onClick={() => setTab('profiles')}
            >
              <FileCode2 size={17} />
              <span>{uiText("配置与导入")}</span>
              {clashStatus?.profiles?.length > 0 && (
                <span className="nav-badge">{clashStatus.profiles.length}</span>
              )}
            </button>

            <button
              className={`nav-item ${tab === 'caps' ? 'active' : ''}`}
              onClick={() => setTab('caps')}
            >
              <Network size={17} />
              <span>{uiText("能力与路由")}</span>
            </button>

            {status?.is_admin && (
              <button
                className={`nav-item ${tab === 'admin' ? 'active' : ''}`}
                onClick={() => setTab('admin')}
              >
                <ShieldCheck size={17} />
                <span>{uiText("网络管理")}</span>
                {pendingEnrollments.length + pendingSubnetCount > 0 && (
                  <span className="nav-badge warn">{pendingEnrollments.length + pendingSubnetCount}</span>
                )}
              </button>
            )}

            <button
              className={`nav-item ${tab === 'logs' ? 'active' : ''}`}
              onClick={() => setTab('logs')}
            >
              <ScrollText size={17} />
              <span>{uiText("日志与设置")}</span>
            </button>
            <button className={tab === 'connections' ? 'nav-item active' : 'nav-item'}
              onClick={() => setTab('connections')}>
              <Network size={17} />
              <span>{uiText('连接设置')}</span>
            </button>
            <button className={tab === 'experiments' ? 'nav-item active' : 'nav-item'}
              onClick={() => setTab('experiments')}>
              <FlaskConical size={17} />
              <span>{uiText('实验功能')}</span>
            </button>
          </nav>

          <div className="sidebar-footer">
            <LanguagePicker />
            <div>{uiText("组网：Noise_IK + Ed25519")}</div>
            <div>{uiText("代理：Mihomo Meta 内核")}</div>
            <a href="https://db-ip.com/" target="_blank" rel="noreferrer">IP Geolocation by DB-IP</a>
          </div>
        </aside>

        {/* Main Content Pane */}
        <main className="content-pane">
          {status?.joined && !status.mesh_paused && status.vip && status.tun_active === false && (
            <div className="alert-warn" role="alert" style={{ marginBottom: 14 }}>
              {uiText("本机虚拟网卡未启用，无法通过")} {status.vip} {uiText("收发系统流量。")}{status.tun_status}
            </div>
          )}
          {/* ==================== TAB 1: OVERVIEW ==================== */}
          {tab === 'overview' && (
            <>
              <div className="page-header">
                <div>
                  <div className="page-title">{uiText("概览面板")}</div>
                  <div className="page-subtitle">
                    {macConsole ? uiText('查看组网状态和路由，在 Clash 代理中管理 Mihomo') : uiText('去中心化 P2P 组网与 Clash 代理协同运行，组网打洞及虚拟网段流量自动绕过代理直连')}
                  </div>
                </div>
                <div style={{ display: 'flex', gap: 8 }}>
                  {status?.joined && (
                    <button className="btn btn-sm" disabled={meshConnectionBusy || status.joining} onClick={handleMeshConnection}>
                      {status.mesh_paused ? uiText('重新连接组网') : uiText('断开组网（保留 Clash）')}
                    </button>
                  )}
                  <button className="btn btn-sm" onClick={refreshAll}>
                    <RefreshCw size={14} /> {uiText("刷新状态")}
                  </button>
                </div>
              </div>

              {status?.mesh_paused && (
                <div className="card" role="status">
                  {uiText("组网已断开，成员身份仍保留。Clash 可继续单独使用。")}
                </div>
              )}

              {!macConsole && !status?.mesh_paused && (
              <div className="bypass-banner">
                <div style={{ display: 'flex', alignItems: 'center', gap: 9 }}>
                  <ShieldCheck size={18} color="#34d399" />
                  <span>
                    <strong>{uiText("组网直连防环保护已就绪：")}</strong>
                    {uiText("已自动为")} <code className="mono">orbnetd.exe</code>{uiText("、虚拟网段")}{' '}
                    <code className="mono">{status?.network?.virtual_cidr || '100.96.0.0/16'}</code>{' '}
                    {uiText("及所有网关分享网段注入 Clash DIRECT 规则、TUN 路由排除与系统代理绕过。")}
                  </span>
                </div>
                <div style={{ display: 'flex', gap: 8, flexShrink: 0 }}>
                  <button className="btn btn-sm" onClick={() => setTab('profiles')}>
                    <Upload size={13} /> {uiText("导入配置")}
                  </button>
                  <button className="btn btn-sm" onClick={() => setTab('clash')}>
                    <Globe size={13} /> {clashStatus?.running ? uiText('管理代理') : uiText('开启 Clash')}
                  </button>
                </div>
              </div>
              )}

              {!status?.joined ? (
                <div className="grid-2">
                  <div className="card">
                    <div className="card-title">
                      <PlusCircle size={18} color="#3b82f6" /> {uiText("新建去中心化组网")}
                    </div>
                    <p style={{ color: 'var(--text-muted)', fontSize: 12.5, marginBottom: 14, lineHeight: 1.6 }}>
                      {uiText("在本机生成 Ed25519 网络根密钥、管理员证书与虚拟网段，无需任何中心服务器即可建网并邀请其他设备。")}
                    </p>
                    <form onSubmit={handleCreateNetwork}>
                      <div className="form-group">
                        <label className="form-label">{uiText("组网名称")}</label>
                        <input
                          className="input"
                          value={createForm.network_name}
                          onChange={(e) => setCreateForm({ ...createForm, network_name: e.target.value })}
                          required
                        />
                      </div>
                      <div className="form-group">
                        <label className="form-label">{uiText("本机设备名")}</label>
                        <input
                          className="input"
                          value={createForm.device_name}
                          onChange={(e) => setCreateForm({ ...createForm, device_name: e.target.value })}
                          placeholder={uiText("例如 WIN-OFFICE")}
                        />
                      </div>
                      <div className="form-group">
                        <label className="form-label">{uiText("虚拟 IPv4 网段 (CIDR)")}</label>
                        <input
                          className="input mono"
                          value={createForm.virtual_cidr}
                          onChange={(e) => setCreateForm({ ...createForm, virtual_cidr: e.target.value })}
                        />
                      </div>
                      <div className="switch-row" style={{ marginBottom: 12 }}>
                        <span>{uiText("同时开启本机 E2EE 中转能力")}</span>
                        <input
                          type="checkbox"
                          checked={createForm.enable_relay}
                          onChange={(e) => setCreateForm({ ...createForm, enable_relay: e.target.checked })}
                        />
                      </div>
                      <button type="submit" className="btn btn-primary" style={{ width: '100%' }} disabled={!daemonOnline}>
                        {uiText("立即创建组网")}
                      </button>
                    </form>
                  </div>

                  <div className="card">
                    <div className="card-title">
                      <KeyRound size={18} color="#10b981" /> {uiText("凭邀请码加入组网")}
                    </div>
                    <p style={{ color: 'var(--text-muted)', fontSize: 12.5, marginBottom: 14, lineHeight: 1.6 }}>
                      {uiText("粘贴管理员签发的")} <code className="mono">orbnet2-</code> {uiText("邀请码。即使所有管理员设备当前关机离线，也可经任意在线联系人节点完成入网。")}
                    </p>
                    <form onSubmit={handleJoinNetwork}>
                      <div className="form-group">
                        <label className="form-label">{uiText("本机设备名称")}</label>
                        <input
                          className="input"
                          value={joinForm.device_name}
                          onChange={(e) => setJoinForm({ ...joinForm, device_name: e.target.value })}
                          placeholder={uiText("默认使用预分配或计算机名")}
                        />
                      </div>
                      <div className="form-group">
                        <label className="form-label">{uiText("邀请码 (orbnet2-...)")}</label>
                        <textarea
                          className="textarea"
                          rows={4}
                          placeholder="orbnet2-..."
                          value={joinForm.invite_code}
                          onChange={(e) => setJoinForm({ ...joinForm, invite_code: e.target.value })}
                          required
                        />
                      </div>
                      <button type="submit" className="btn btn-primary" style={{ width: '100%' }} disabled={!daemonOnline}>
                        {uiText("验证签名并加入组网")}
                      </button>
                    </form>
                  </div>
                </div>
              ) : (
                <>
                  <div className="grid-4">
                    <div className="stat-card">
                      <div className="stat-label">
                        <Radio size={14} color="#38bdf8" /> {uiText("本机虚拟 IP")}
                      </div>
                      <div className="stat-value" style={{ color: '#38bdf8' }}>
                        {status.vip || uiText('待批准')}
                      </div>
                      <div className="stat-hint">
                        {uiText("网段")} {status.network?.virtual_cidr} · MTU {status.network?.mtu}
                      </div>
                    </div>

                    <div className="stat-card">
                      <div className="stat-label">
                        <Activity size={14} color="#10b981" /> {uiText("NAT 与公网映射")}
                      </div>
                      <div className="stat-value">
                        {status.nat_type === 'cone'
                          ? uiText('锥形 NAT')
                          : status.nat_type === 'symmetric'
                          ? uiText('对称型 NAT')
                          : uiText('探测中 / 局域网')}
                      </div>
                      <div className="stat-hint">{status.public_addr || `${uiText("本地 UDP :")}${status.direct_port}`}</div>
                    </div>

                    <div className="stat-card">
                      <div className="stat-label">
                        <ArrowUpDown size={14} color="#a78bfa" /> {uiText("组网加密流量")}
                      </div>
                      <div className="stat-value">
                        ↑ {formatBytes(status.total_tx_bytes)}
                      </div>
                      <div className="stat-hint">
                        ↓ {formatBytes(status.total_rx_bytes)} {uiText("· 中转")} {formatBytes(status.relayed_bytes)}
                      </div>
                    </div>

                    <div className="stat-card">
                      <div className="stat-label">
                        <Globe size={14} color="#22d3ee" /> {macConsole ? uiText("已安装系统路由") : uiText("Clash 代理内核")}
                      </div>
                      <div className="stat-value" style={{ color: clashStatus?.running ? '#34d399' : '#94a3b8' }}>
                        {macConsole ? status.os_route_count : clashStatus?.running ? `${clashStatus.mode.toUpperCase()}${uiText(" 运行中")}` : uiText('已关闭')}
                      </div>
                      <div className="stat-hint">
                        {macConsole ? uiText('记录成功安装的路由，不代表实时可达') : clashStatus?.running
                          ? `${uiText("端口 :")}${clashStatus.mixed_port}${uiText(" · 已绕过 ")}${clashStatus.bypass_rules?.length || 0}${uiText(" 条组网规则")}`
                          : uiText('点击侧边栏“Clash 代理”一键启动')}
                      </div>
                    </div>
                  </div>

                  <div className="grid-2">
                    <div className="card">
                      <div className="card-title">{uiText("本机身份与网卡状态")}</div>
                      <table className="table">
                        <tbody>
                          <tr>
                            <td style={{ color: 'var(--text-muted)', width: 130 }}>{uiText("设备名称")}</td>
                            <td>
                              <strong>{status.device_name}</strong>{' '}
                              {status.is_admin && <span className="pill pill-purple">{uiText("管理员")}</span>}{' '}
                              {status.caps?.relay?.on && <span className="pill pill-amber">{uiText("中转节点")}</span>}
                            </td>
                          </tr>
                          <tr>
                            <td style={{ color: 'var(--text-muted)' }}>{uiText("节点公钥 (X25519)")}</td>
                            <td className="mono" style={{ fontSize: 12 }}>
                              {status.node_pk.slice(0, 24)}...
                              <button
                                className="btn btn-sm"
                                style={{ marginLeft: 8, padding: '2px 7px' }}
                                onClick={() => copyText(status.node_pk, uiText('节点公钥已复制'))}
                              >
                                <Copy size={12} />
                              </button>
                            </td>
                          </tr>
                          <tr>
                            <td style={{ color: 'var(--text-muted)' }}>{uiText("网络 ID (根公钥)")}</td>
                            <td className="mono" style={{ fontSize: 12 }}>
                              {status.network?.net_id?.slice(0, 24)}...
                              <button
                                className="btn btn-sm"
                                style={{ marginLeft: 8, padding: '2px 7px' }}
                                onClick={() => copyText(status.network?.net_id, uiText('网络根公钥已复制'))}
                              >
                                <Copy size={12} />
                              </button>
                            </td>
                          </tr>
                          <tr>
                            <td style={{ color: 'var(--text-muted)' }}>{uiText("虚拟网卡状态")}</td>
                            <td style={{ fontSize: 12.5 }}>{status.tun_status}</td>
                          </tr>
                          <tr>
                            <td style={{ color: 'var(--text-muted)' }}>{uiText("物理局域网 IP")}</td>
                            <td className="mono" style={{ fontSize: 12 }}>
                              {(status.lan_ips || []).join(', ') || uiText('无')} {uiText("(已排除 Clash TUN 网卡)")}
                            </td>
                          </tr>
                        </tbody>
                      </table>
                    </div>

                    <div className="card">
                      <div className="card-title">{uiText("去中心化公共会合与安全态势")}</div>
                      <table className="table">
                        <tbody>
                          <tr>
                            <td style={{ color: 'var(--text-muted)', width: 140 }}>{uiText("公共 MQTT 收件箱")}</td>
                            <td>
                              <span className={status.mqtt_connected > 0 ? 'pill pill-green' : 'pill pill-amber'}>
                                {status.mqtt_connected} / {status.mqtt_total} {uiText("Broker 在线")}
                              </span>
                            </td>
                          </tr>
                          <tr>
                            <td style={{ color: 'var(--text-muted)' }}>{uiText("MQTT 列表")}</td>
                            <td className="mono" style={{ fontSize: 12 }}>
                              {(status.network?.mqtts || []).join(', ')}
                            </td>
                          </tr>
                          <tr>
                            <td style={{ color: 'var(--text-muted)' }}>{uiText("网络状态版本")}</td>
                            <td className="mono" style={{ fontSize: 12 }}>
                              Rev #{status.network?.revision} · K_net v{status.network?.knet_ver}
                            </td>
                          </tr>
                          <tr>
                            <td style={{ color: 'var(--text-muted)' }}>{uiText("ACL 规则拦截包数")}</td>
                            <td className="mono">{status.acl_dropped} {uiText("个非法数据包已丢弃")}</td>
                          </tr>
                          <tr>
                            <td style={{ color: 'var(--text-muted)' }}>{uiText("状态摘要 (BLAKE2b)")}</td>
                            <td className="mono" style={{ fontSize: 12 }}>
                              {status.network?.state_digest?.slice(0, 24)}...
                            </td>
                          </tr>
                        </tbody>
                      </table>
                    </div>
                  </div>
                </>
              )}
            </>
          )}

          {/* ==================== TAB 2: DEVICES ==================== */}
          {tab === 'devices' && (
            <>
              <div className="page-header">
                <div>
                  <div className="page-title">{uiText("组网设备 (")}{peersData.members.length})</div>
                  <div className="page-subtitle">
                    {uiText("自动维护局域网直连、跨网 UDP 打洞直连与端到端加密中转线路（均跳过 Clash 代理）")}
                  </div>
                </div>
                {status?.is_admin && (
                  <button className="btn btn-primary btn-sm" onClick={() => setTab('admin')}>
                    <PlusCircle size={14} /> {uiText("邀请新设备")}
                  </button>
                )}
              </div>

              <DeviceTopology members={daemonOnline && !status?.mesh_paused ? peersData.members : []}>
              <div key="list" className="device-list">
                {(peersData.members || []).map((m) => (
                  <div className="device-card" key={m.node_pk}>
                    <div className="device-main">
                      <span
                        className={`status-dot ${
                          m.link_mode === 'relayed'
                            ? 'relayed'
                            : m.online
                            ? 'online'
                            : 'offline'
                        }`}
                      />
                      <div>
                        <div className="device-name-row">
                          <span className="device-name">{m.name}</span>
                          <span className="mono" style={{ color: '#38bdf8', fontWeight: 600 }}>
                            {m.vip}
                          </span>
                          {linkBadge(m)}
                          {m.is_provisional && <span className="pill pill-amber">{uiText("许可入网 · 待自动转正")}</span>}
                          {m.relay_on && <span className="pill pill-muted">{uiText("中转 (")}{m.relay_max_mbps}M)</span>}
                          {(m.subnets || []).map((s, idx) => (
                            <span
                              className={`pill ${s.approved || !status?.network?.subnet_require_approval ? 'pill-cyan' : 'pill-amber'}`}
                              key={idx}
                            >
                              {uiText("网关")} {s.cidr}
                              {s.map ? ` → ${s.map}` : ''}
                              {!s.approved && status?.network?.subnet_require_approval ? uiText(' · 待审核') : ''}
                            </span>
                          ))}
                        </div>
                        <div className="device-meta">
                          <span>{uiText("系统:")} {m.os}</span>
                          {!m.is_self && m.online && (
                            <span>{uiText("延迟:")} {m.rtt_ms > 0 ? `${m.rtt_ms} ms` : '—'}</span>
                          )}
                          {m.endpoint && <span>{uiText("物理端点:")} {m.endpoint}</span>}
                          <span>
                            {uiText("流量: ↑")} {formatBytes(m.tx_bytes)} / ↓ {formatBytes(m.rx_bytes)}
                          </span>
                          <span className="mono">{uiText("证书 v")}{m.cert_ver}</span>
                        </div>
                      </div>
                    </div>

                    <div className="device-actions">
                      {!m.is_self && (
                        <button className="btn btn-sm" onClick={() => handlePing(m)} disabled={!m.online}>
                          <Activity size={13} /> Ping
                        </button>
                      )}
                      {status?.is_admin && (
                        <button
                          className="btn btn-sm"
                          onClick={() => setEditingMember(JSON.parse(JSON.stringify(m)))}
                        >
                          <Sliders size={13} /> {uiText("规则")}
                        </button>
                      )}
                      {status?.is_admin && !m.is_self && (
                        <button className="btn btn-danger btn-sm" onClick={() => handleKick(m)}>
                          <Trash2 size={13} /> {uiText("踢出")}
                        </button>
                      )}
                    </div>
                  </div>
                ))}
              </div>
              </DeviceTopology>
            </>
          )}

          {/* ==================== TAB 3: CLASH PROXIES ==================== */}
          {tab === 'clash' && (
            <>
              <div className="page-header">
                <div>
                  <div className="page-title">{uiText("Clash 代理控制中心 (Mihomo 内核)")}</div>
                  <div className="page-subtitle">
                    {uiText("外网流量走 Clash 代理规则，OrbNet 组网控制与虚拟网段数据自动跳过代理直连")}
                  </div>
                </div>
                <div className="mode-tabs">
                  {[
                    { id: 'rule', label: uiText('规则 (Rule)') },
                    { id: 'global', label: uiText('全局 (Global)') },
                    { id: 'direct', label: uiText('直连 (Direct)') }
                  ].map((m) => (
                    <button
                      key={m.id}
                      className={`mode-tab ${(clashStatus?.mode || 'rule') === m.id ? 'active' : ''}`}
                      onClick={() => handleClashPatch({ mode: m.id }, `${uiText("已切换为 ")}${m.label}${uiText(" 模式")}`)}
                    >
                      {m.label}
                    </button>
                  ))}
                </div>
              </div>

              {clashStatus?.last_error && (
                <div className="alert-warn" style={{ marginBottom: 14 }}>
                  {uiText("Clash 状态提示：")}{clashStatus.last_error}
                </div>
              )}

              <div className="grid-4">
                <div className="stat-card">
                  <div className="stat-label">{uiText("Clash (Mihomo) 内核")}</div>
                  <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between' }}>
                    <span className="stat-value" style={{ color: clashStatus?.running ? '#34d399' : '#94a3b8' }}>
                      {clashStatus?.running ? uiText('运行中') : uiText('已停止')}
                    </span>
                    <button
                      className={`btn btn-sm ${clashStatus?.running ? 'btn-danger' : 'btn-primary'}`}
                      onClick={() =>
                        handleClashPatch(
                          { enabled: !clashStatus?.running },
                          !clashStatus?.running ? uiText('Clash 内核已启动') : uiText('Clash 内核已停止')
                        )
                      }
                    >
                      {clashStatus?.running ? uiText('停止内核') : uiText('启动内核')}
                    </button>
                  </div>
                  <div className="stat-hint">
                    {clashStatus?.running ? `PID ${clashStatus.pid}${uiText(" · 控制端口 :")}${clashStatus.ctrl_port}` : uiText('内置 Mihomo v1.19.35')}
                  </div>
                </div>

                <div className="stat-card">
                  <div className="stat-label" id="windows-proxy-label">{macConsole ? 'macOS' : 'Windows'} {uiText("系统代理")}</div>
                  <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between' }}>
                    <span className="stat-value" style={{ color: clashStatus?.system_proxy ? '#38bdf8' : '#94a3b8' }}>
                      {clashStatus?.system_proxy ? uiText('已开启') : uiText('未开启')}
                    </span>
                    <input
                      type="checkbox"
                      role="switch"
                      className="status-switch"
                      aria-labelledby="windows-proxy-label"
                      checked={!!clashStatus?.system_proxy}
                      onChange={(e) =>
                        handleClashPatch(
                          { enabled: true, system_proxy: e.target.checked },
                          e.target.checked
                            ? uiText('系统代理已开启，已添加组网绕过规则')
                            : uiText('系统代理已关闭')
                        )
                      }
                    />
                  </div>
                  <div className="stat-hint">127.0.0.1:{clashStatus?.mixed_port || 7892} {uiText("(自动绕过组网网段)")}</div>
                </div>

                {macConsole ? (
                  <div className="stat-card">
                    <div className="stat-label">{uiText("本地 HTTP / SOCKS5")}</div>
                    <div className="stat-value mono" style={{ fontSize: 16 }}>127.0.0.1:{clashStatus?.mixed_port || 7892}</div>
                    <div className="stat-hint">{uiText("仅本机访问 · 独立于组网 utun")}</div>
                  </div>
                ) : (
                <div className="stat-card">
                  <div className="stat-label" id="clash-tun-label">{uiText("Clash TUN 虚拟网卡")}</div>
                  <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between' }}>
                    <span className="stat-value" style={{ color: clashStatus?.tun_actual === 1 ? '#fbbf24' : '#94a3b8' }}>
                      {clashStatus?.tun_actual === 1 ? uiText('内核已开启') : clashStatus?.tun_actual === 0 ? uiText('内核未开启') : uiText('内核状态未知')}
                    </span>
                    <input
                      type="checkbox"
                      role="switch"
                      className="status-switch"
                      aria-labelledby="clash-tun-label"
                      checked={!!clashStatus?.tun_enable}
                      onChange={(e) =>
                        handleClashPatch(
                          { enabled: true, tun_enable: e.target.checked },
                          e.target.checked
                            ? uiText('已请求开启 TUN，正在验证')
                            : uiText('已请求关闭 TUN')
                        )
                      }
                    />
                  </div>
                  {clashStatus?.tun_health && <div className="stat-hint">{clashStatus.tun_health}</div>}
                  <div className="stat-hint">
                    {clashStatus?.guarded_tun
                      ? uiText('防回环模式 · 关闭 TUN 后恢复出口转发')
                      : uiText('防回环模式会临时暂停物理出口的 IPv4 转发')}
                  </div>
                  {new URLSearchParams(window.location.search).get('shell') === 'native' && !clashStatus?.guarded_tun && (
                    <button
                      className="btn btn-sm"
                      style={{ marginTop: 8 }}
                      disabled={!clashStatus?.running || clashStatus.tun_enable || clashStatus.tun_actual !== 0}
                      onClick={handleGuardedTun}
                    >
                      {uiText("开启 TUN（防回环）")}
                    </button>
                  )}
                </div>
                )}

                <div className="stat-card">
                  <div className="stat-label">{uiText("当前激活配置档案")}</div>
                  <div className="stat-value" style={{ fontSize: 15, color: '#93c5fd', whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis' }}>
                    {(clashStatus?.profiles || []).find((p) => p.active)?.name || uiText('默认配置')}
                  </div>
                  <div className="stat-hint">
                    <span style={{ color: '#60a5fa', cursor: 'pointer' }} onClick={() => setTab('profiles')}>
                      {uiText("切换或导入配置 (")}{clashStatus?.profiles?.length || 1}) →
                    </span>
                  </div>
                </div>
              </div>

              {!clashStatus?.running ? (
                <div className="card" style={{ textAlign: 'center', padding: '36px 20px' }}>
                  <div style={{ fontSize: 15, fontWeight: 600, marginBottom: 8 }}>
                    {uiText("Clash 内核当前未启动")}
                  </div>
                  <div style={{ color: 'var(--text-muted)', fontSize: 13, marginBottom: 16 }}>
                    {uiText("您可先前往“配置与导入”导入本地 YAML、订阅链接或节点分享链接，然后一键启动内核。")}
                  </div>
                  <div style={{ display: 'flex', justifyContent: 'center', gap: 10 }}>
                    <button className="btn" onClick={() => setTab('profiles')}>
                      <Upload size={14} /> {uiText("导入 Clash 配置")}
                    </button>
                    <button
                      className="btn btn-primary"
                      onClick={() => handleClashPatch({ enabled: true }, uiText('Clash 内核已启动'))}
                    >
                      {uiText("立即启动 Clash 内核")}
                    </button>
                  </div>
                </div>
              ) : (
                <>
                  {proxyGroups.map((grp) => (
                    <div className="card" key={grp.name}>
                      <div className="card-title" style={{ justifyContent: 'space-between' }}>
                        <div style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
                          <span>{grp.name}</span>
                          <span className="pill pill-muted">{grp.type}</span>
                          <span className="pill pill-cyan">{uiText("当前:")} {grp.now}</span>
                        </div>
                        <button
                          className="btn btn-sm"
                          disabled={testingGroup === grp.name}
                          onClick={() => handleTestGroupDelays(grp.name, grp.all)}
                        >
                          <Zap size={13} /> {testingGroup === grp.name ? uiText('测速中...') : uiText('一键测速')}
                        </button>
                      </div>

                      <div className="proxy-grid">
                        {(grp.all || []).map((nodeName) => {
                          const nodeObj = clashProxies[nodeName] || {};
                          const hist = nodeObj.history || [];
                          const lastDelay =
                            delays[nodeName] ||
                            (hist.length > 0 && hist[hist.length - 1].delay > 0
                              ? `${hist[hist.length - 1].delay} ms`
                              : '');
                          const isSelected = grp.now === nodeName;
                          return (
                            <div
                              key={nodeName}
                              className={`proxy-node-card ${isSelected ? 'selected' : ''}`}
                              onClick={() =>
                                grp.type === 'Selector' && handleSelectProxy(grp.name, nodeName)
                              }
                            >
                              <div className="proxy-node-name" title={nodeName}>
                                {nodeName}
                              </div>
                              <div className="proxy-node-meta">
                                <span>{nodeObj.type || 'Proxy'}</span>
                                <span
                                  style={{
                                    color:
                                      lastDelay && lastDelay !== uiText('超时') ? '#34d399' : 'var(--text-dim)',
                                    fontWeight: 600
                                  }}
                                  onClick={(e) => handleTestSingleDelay(nodeName, e)}
                                  title={uiText("点击单独测速")}
                                >
                                  {lastDelay || uiText('测速')}
                                </span>
                              </div>
                            </div>
                          );
                        })}
                      </div>
                    </div>
                  ))}

                  <div className="card">
                    <div className="card-title" style={{ justifyContent: 'space-between' }}>
                      <span>{uiText("实时连接与分流验证 (")}{clashConns.length})</span>
                      <button
                        className="btn btn-sm"
                        onClick={async () => {
                          await api.closeClashConnections();
                          notify(uiText('已断开所有活动代理连接'));
                          refreshAll();
                        }}
                      >
                        {uiText("断开全部连接")}
                      </button>
                    </div>
                    {clashConns.length === 0 ? (
                      <div style={{ color: 'var(--text-dim)', fontSize: 12.5 }}>{uiText("暂无活动连接")}</div>
                    ) : (
                      <table className="table">
                        <thead>
                          <tr>
                            <th>{uiText("目标地址")}</th>
                            <th>{uiText("进程")}</th>
                            <th>{uiText("命中规则")}</th>
                            <th>{uiText("出站链路")}</th>
                            <th>{uiText("流量")}</th>
                          </tr>
                        </thead>
                        <tbody>
                          {clashConns.map((c) => {
                            const host = c.metadata?.host || c.metadata?.destinationIP || '';
                            const port = c.metadata?.destinationPort || '';
                            const proc = c.metadata?.process || '-';
                            const chains = (c.chains || []).slice().reverse().join(' → ');
                            const isDirect = (c.chains || []).includes('DIRECT');
                            return (
                              <tr key={c.id}>
                                <td className="mono" style={{ fontSize: 12 }}>
                                  {host}:{port}
                                </td>
                                <td className="mono" style={{ fontSize: 12 }}>{proc}</td>
                                <td style={{ fontSize: 12 }}>
                                  {c.rule} {c.rulePayload ? `(${c.rulePayload})` : ''}
                                </td>
                                <td>
                                  <span className={isDirect ? 'pill pill-green' : 'pill pill-cyan'}>
                                    {chains || 'DIRECT'}
                                  </span>
                                </td>
                                <td className="mono" style={{ fontSize: 12 }}>
                                  ↑{formatBytes(c.upload)} ↓{formatBytes(c.download)}
                                </td>
                              </tr>
                            );
                          })}
                        </tbody>
                      </table>
                    )}
                  </div>
                </>
              )}
            </>
          )}

          {/* ==================== TAB 4: MULTI-PROFILES & 6-IN-1 IMPORT ==================== */}
          {tab === 'profiles' && (
            <div
              onDragOver={(e) => {
                e.preventDefault();
                setIsDraggingFile(true);
              }}
              onDragLeave={() => setIsDraggingFile(false)}
              onDrop={(e) => {
                e.preventDefault();
                setIsDraggingFile(false);
                if (e.dataTransfer?.files?.length) {
                  importFilesList(e.dataTransfer.files);
                }
              }}
            >
              <div className="page-header">
                <div>
                  <div className="page-title">{uiText("Clash 配置档案与多方式导入")}</div>
                  <div className="page-subtitle">
                    {uiText("支持本地文件选择、拖拽导入、订阅链接、剪贴板、clash:// 深链、以及 vless/vmess/trojan/ss/hy2/Base64 节点链接离线转换")}
                  </div>
                </div>
                <button
                  className="btn btn-sm"
                  onClick={() => api.openClashProfilesDir()}
                  title={macConsole ? uiText('在访达中打开配置目录') : uiText('在资源管理器打开 profiles 目录')}
                >
                  <FolderOpen size={14} /> {uiText("打开配置目录")}
                </button>
              </div>

              {/* Hidden native file input */}
              <input
                ref={fileInputRef}
                type="file"
                multiple
                accept=".yaml,.yml,.txt,.conf"
                style={{ display: 'none' }}
                onChange={(e) => importFilesList(e.target.files)}
              />

              {/* Quick Smart URL / Deep-link / Node Link Input Bar */}
              <form onSubmit={handleQuickSmartImport} style={{ display: 'flex', gap: 9, marginBottom: 12 }}>
                <input
                  className="input mono"
                  placeholder={macConsole ? uiText('粘贴订阅地址、clash:// 链接或节点分享链接') : uiText('粘贴订阅链接、本地配置文件路径、clash:// 深链或单条分享节点')}
                  value={quickUrlInput}
                  onChange={(e) => setQuickUrlInput(e.target.value)}
                />
                <button
                  type="submit"
                  className="btn btn-primary"
                  style={{ flexShrink: 0 }}
                  disabled={importBusy || !quickUrlInput.trim()}
                >
                  {importBusy ? uiText('导入中...') : uiText('一键智能导入')}
                </button>
              </form>

              {/* 6-in-1 Action Toolbar */}
              <div className="import-toolbar">
                <button className="btn btn-sm" onClick={() => fileInputRef.current?.click()} disabled={importBusy}>
                  <Upload size={14} color="#38bdf8" /> {uiText("选择本地配置文件 (.yaml/.yml/.txt)")}
                </button>
                <button className="btn btn-sm" onClick={handleClipboardImport} disabled={importBusy}>
                  <ClipboardPaste size={14} color="#34d399" /> {uiText("从剪贴板智能导入")}
                </button>
                <button className="btn btn-sm" onClick={() => setSubModalOpen(true)}>
                  <Globe size={14} color="#60a5fa" /> {uiText("高级订阅导入 (自定义 UA / 代理更新)")}
                </button>
                <button className="btn btn-sm" onClick={() => setLinksModalOpen(true)}>
                  <Link2 size={14} color="#c084fc" /> {uiText("节点分享链接 / Base64 批量转换")}
                </button>
                <button className="btn btn-sm" onClick={handleCreateBlankProfile}>
                  <FilePlus2 size={14} color="#fbbf24" /> {uiText("新建空白配置")}
                </button>
              </div>

              {/* Drag & Drop Bar */}
              <div
                className={`dropzone-bar ${isDraggingFile ? 'dragging' : ''}`}
                onClick={() => fileInputRef.current?.click()}
              >
                <div style={{ display: 'flex', alignItems: 'center', gap: 10 }}>
                  <Upload size={18} color="#38bdf8" />
                  <div>
                    <div style={{ fontWeight: 600, fontSize: 13 }}>
                      {uiText("将本地 Clash 配置文件（.yaml / .yml）或节点列表（.txt）直接拖拽到此处即可导入")}
                    </div>
                    <div style={{ fontSize: 11.5, color: 'var(--text-muted)', marginTop: 2 }}>
                      {uiText("支持一次拖入多个文件；导入与切换时均会自动注入 OrbNet 组网跳过代理规则")}
                    </div>
                  </div>
                </div>
                <span className="pill pill-cyan">{uiText("点击或拖入文件")}</span>
              </div>

              {/* Multi-Profile Cards Grid */}
              <div className="profiles-grid">
                {(clashStatus?.profiles || []).map((p) => {
                  const usedBytes = Number(p.upload_bytes || 0) + Number(p.download_bytes || 0);
                  const totalBytes = Number(p.total_bytes || 0);
                  const pct = totalBytes > 0 ? Math.min(100, Math.round((usedBytes / totalBytes) * 100)) : 0;
                  return (
                    <div
                      key={p.id}
                      className={`profile-card ${p.active ? 'active' : ''}`}
                      onClick={async () => {
                        if (!p.active) {
                          const res = await api.activateClashProfile(p.id);
                          if (res.ok) {
                            setClashStatus(res);
                            notify(`${uiText("已切换激活配置：")}${p.name}`);
                            refreshAll();
                          }
                        }
                      }}
                    >
                      <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 8 }}>
                        <div style={{ display: 'flex', alignItems: 'center', gap: 8, minWidth: 0 }}>
                          <span
                            style={{
                              fontWeight: 700,
                              fontSize: 14.5,
                              whiteSpace: 'nowrap',
                              overflow: 'hidden',
                              textOverflow: 'ellipsis'
                            }}
                          >
                            {p.name}
                          </span>
                          <span
                            className={`pill ${
                              p.type === 'remote'
                                ? 'pill-cyan'
                                : p.type === 'nodes'
                                ? 'pill-purple'
                                : 'pill-muted'
                            }`}
                          >
                            {p.type === 'remote' ? uiText('远程订阅') : p.type === 'nodes' ? uiText('分享节点') : uiText('本地文件')}
                          </span>
                        </div>
                        {p.active ? (
                          <span className="pill pill-green">{uiText("当前使用")}</span>
                        ) : (
                          <span style={{ fontSize: 11.5, color: 'var(--text-dim)' }}>{uiText("点击启用")}</span>
                        )}
                      </div>

                      <div style={{ fontSize: 12, color: 'var(--text-muted)', display: 'flex', justifyContent: 'space-between' }}>
                        <span>{uiText("包含")} {p.proxy_count || 0} {uiText("个代理节点")}</span>
                        <span>
                          {uiText("更新于")} {p.updated_at ? new Date(p.updated_at * 1000).toLocaleString() : '-'}
                        </span>
                      </div>

                      {p.has_userinfo && (
                        <div>
                          <div style={{ display: 'flex', justifyContent: 'space-between', fontSize: 11.5, color: '#cbd5e1' }}>
                            <span>
                              {uiText("已用")} {formatBytes(usedBytes)} / {totalBytes > 0 ? formatBytes(totalBytes) : uiText('不限')} ({pct}%)
                            </span>
                            {p.expire_sec > 0 && (
                              <span>{uiText("到期")} {new Date(p.expire_sec * 1000).toLocaleDateString()}</span>
                            )}
                          </div>
                          <div className="quota-bar-bg">
                            <div className="quota-bar-fill" style={{ width: `${pct}%` }} />
                          </div>
                        </div>
                      )}

                      <div
                        style={{ display: 'flex', gap: 6, marginTop: 2 }}
                        onClick={(e) => e.stopPropagation()}
                      >
                        {p.type === 'remote' && (
                          <button
                            className="btn btn-sm"
                            disabled={refreshingId === p.id}
                            onClick={async () => {
                              setRefreshingId(p.id);
                              try {
                                const res = await api.refreshClashProfile(p.id);
                                if (res.ok) {
                                  setClashStatus(res);
                                  notify(`${uiText("已更新订阅：")}${p.name}`);
                                } else {
                                  notify(res.error || uiText('更新失败'));
                                }
                              } finally {
                                setRefreshingId('');
                              }
                            }}
                          >
                            <RefreshCw size={12} /> {refreshingId === p.id ? uiText('更新中') : uiText('更新')}
                          </button>
                        )}
                        <button className="btn btn-sm" onClick={(e) => handleOpenProfileEditor(p, e)}>
                          <FileCode2 size={12} /> {uiText("编辑 YAML")}
                        </button>
                        <button className="btn btn-sm" onClick={() => setMetaModal({ ...p })}>
                          <Edit3 size={12} /> {uiText("属性")}
                        </button>
                        {(clashStatus?.profiles?.length || 0) > 1 && (
                          <button
                            className="btn btn-danger btn-sm"
                            style={{ marginLeft: 'auto' }}
                            onClick={async () => {
                              if (window.confirm(`${uiText("确定删除配置档案 \"")}${p.name}${uiText("\" 吗？")}`)) {
                                const res = await api.deleteClashProfile(p.id);
                                if (res.ok) {
                                  setClashStatus(res);
                                  notify(uiText('已删除配置档案'));
                                }
                              }
                            }}
                          >
                            <Trash2 size={12} />
                          </button>
                        )}
                      </div>
                    </div>
                  );
                })}
              </div>

              {/* Auto-Injected Mesh Bypass Inspector */}
              <div className="card">
                <div className="card-title" style={{ justifyContent: 'space-between' }}>
                  <span>{uiText("自动注入的组网跳过代理规则 (无论切换哪份配置档案均强制生效)")}</span>
                  <button
                    className="btn btn-sm"
                    onClick={() => setShowRuntimePreview(!showRuntimePreview)}
                  >
                    {showRuntimePreview ? uiText('收起完整 runtime.yaml') : uiText('查看合并后 runtime.yaml')}
                  </button>
                </div>

                {!showRuntimePreview ? (
                  <div className="grid-2" style={{ marginBottom: 0 }}>
                    <div>
                      <div style={{ fontSize: 12, color: 'var(--text-muted)', marginBottom: 6 }}>
                        {macConsole ? uiText('Clash 组网直连规则') : uiText('顶层 Clash 分流与 TUN 路由排除规则')}
                      </div>
                      <div className="code-box" style={{ maxHeight: 150, overflowY: 'auto', margin: 0 }}>
                        {(clashStatus?.bypass_rules || []).map((r, i) => (
                          <div key={i}>- {r}</div>
                        ))}
                      </div>
                    </div>
                    <div>
                      <div style={{ fontSize: 12, color: 'var(--text-muted)', marginBottom: 6 }}>
                        {macConsole ? uiText('macOS 系统代理绕过网段') : uiText('Windows 系统代理绕过列表 (ProxyOverride)')}
                      </div>
                      <div className="code-box" style={{ maxHeight: 150, overflowY: 'auto', margin: 0, color: '#94a3b8' }}>
                        {clashStatus?.proxy_override || uiText('开启系统代理时自动绕过组网网段和网关网段')}
                      </div>
                    </div>
                  </div>
                ) : (
                  <textarea
                    className="textarea"
                    style={{ height: 280, color: '#93c5fd' }}
                    value={runtimeYaml}
                    readOnly
                  />
                )}
              </div>
            </div>
          )}

          {/* ==================== TAB 5: CAPABILITIES & ROUTES ==================== */}
          {tab === 'caps' && (
            <>
              <div className="page-header">
                <div>
                  <div className="page-title">{uiText("本机能力与去中心化路由表")}</div>
                  <div className="page-subtitle">
                    {uiText("任何节点均可按需开启端到端加密中转能力或分享所在内网网段")}{!macConsole && uiText('（分享网段自动同步至 Clash 直连绕过）')}
                  </div>
                </div>
                <button className="btn btn-primary btn-sm" onClick={handleSaveCaps} disabled={!status?.joined}>
                  {uiText("保存并同步本机能力")}
                </button>
              </div>

              <div className="grid-2">
                <div className="card">
                  <div className="card-title">
                    {uiText("端到端加密中转能力 (Relay)")}{' '}
                    {capsDirty ? (
                      <span className="pill pill-amber">{uiText("未保存")}</span>
                    ) : status?.caps?.pending_sync ? (
                      <span className="pill pill-amber">{uiText("等待管理员签名同步")}</span>
                    ) : status?.caps?.relay?.cert_on ? (
                      <span className="pill pill-green">{uiText("已生效")}</span>
                    ) : null}
                  </div>
                  <p style={{ fontSize: 12.5, color: 'var(--text-muted)', marginBottom: 12, lineHeight: 1.55 }}>
                    {uiText("开启后，当组网内其他两台严苛 NAT 设备打洞失败时，本机可帮忙转发它们的端到端 Noise 密文（本机无法解密内容）。")}
                  </p>
                  <div className="switch-row">
                    <span>{uiText("启用中转服务")}</span>
                    <input
                      type="checkbox"
                      checked={capsForm.relay_on}
                      onChange={(e) => {
                        setCapsDirty(true);
                        setCapsForm({ ...capsForm, relay_on: e.target.checked });
                      }}
                    />
                  </div>
                  <div className="form-group" style={{ marginTop: 12 }}>
                    <label className="form-label">{uiText("最大中转带宽上限 (Mbps)")}</label>
                    <input
                      type="number"
                      className="input"
                      value={capsForm.max_mbps}
                      onChange={(e) => {
                        setCapsDirty(true);
                        setCapsForm({ ...capsForm, max_mbps: Number(e.target.value) });
                      }}
                    />
                  </div>
                  <div className="form-group">
                    <label className="form-label">{uiText("最大同时中转节点对数")}</label>
                    <input
                      type="number"
                      className="input"
                      value={capsForm.max_pairs}
                      onChange={(e) => {
                        setCapsDirty(true);
                        setCapsForm({ ...capsForm, max_pairs: Number(e.target.value) });
                      }}
                    />
                  </div>
                </div>

                <div className="card">
                  <div className="card-title">{uiText("内网网段分享 (Gateway & 冲突映射)")}</div>
                  <p style={{ fontSize: 12.5, lineHeight: 1.6, marginBottom: 10 }}>
                    {uiText("已批准的直连网段自动使用本机局域网地址转发 TCP、UDP 和 ping。无需在路由器上添加回程路由。")}
                  </p>
                  {status?.nat_status && status.nat_status !== 'off' && (
                    <div className={status.nat_status === 'load_failed' ? 'alert-warn' : 'form-label'}>
                      {{idle:uiText('NAT 等待流量'), active:uiText('NAT 已启动'), load_failed:uiText('NAT 加载失败，请检查 orbnat.dll')}[status.nat_status]}
                      {' · '}{uiText("接收")} {status.nat_input} {uiText("包 · 回传")} {status.nat_replies} {uiText("包 · 拦截或丢弃")} {status.nat_drops} {uiText("包")}
                    </div>
                  )}
                  <p style={{ fontSize: 12.5, color: 'var(--text-muted)', marginBottom: 12, lineHeight: 1.55 }}>
                    {uiText("支持配置映射网段（如")} <code className="mono">192.168.1.0/24 → 100.81.1.0/24</code>{uiText("）。其他成员遇到本地网段冲突时将自动仅安装映射网段路由。")}
                  </p>
                  <div style={{ display: 'flex', gap: 8, marginBottom: 12 }}>
                    <input
                      className="input mono"
                      placeholder={uiText("原网段 如 192.168.1.0/24")}
                      value={newSubnet.cidr}
                      onChange={(e) => setNewSubnet({ ...newSubnet, cidr: e.target.value })}
                    />
                    <input
                      className="input mono"
                      placeholder={uiText("映射网段(可选) 100.81.1.0/24")}
                      value={newSubnet.map}
                      onChange={(e) => setNewSubnet({ ...newSubnet, map: e.target.value })}
                    />
                    <button className="btn btn-sm" onClick={handleAddLocalSubnet}>
                      {uiText("添加")}
                    </button>
                  </div>
                  {(capsForm.subnets || []).map((s, idx) => (
                    <div className="switch-row" key={`${s.cidr}-${s.map}-${idx}`}>
                      <span className="mono">
                        {s.cidr} {s.map ? `→ ${s.map}` : ''}{' '}
                        {s.state === 'approved' ? (
                          <span className="pill pill-green">{uiText("已生效")}</span>
                        ) : s.state === 'pending_approval' ? (
                          <span className="pill pill-amber">{uiText("待管理员审核")}</span>
                        ) : (
                          <span className="pill pill-muted">{uiText("等待管理员上线签名")}</span>
                        )}
                      </span>
                      <button className="btn btn-danger btn-sm" onClick={() => handleRemoveLocalSubnet(idx)}>
                        {uiText("移除")}
                      </button>
                    </div>
                  ))}
                  <p style={{ fontSize: 12, color: 'var(--text-muted)', marginTop: 8 }}>
                    {uiText("网段需管理员签名")}{status?.network?.subnet_require_approval ? uiText('并审核') : ''}{uiText("后才会下发到其他成员的路由表；本机分享的网段不会出现在本机路由表中。")}
                  </p>
                </div>
              </div>

              <div className="card">
                <div className="card-title">{macConsole ? uiText("组网路由表") : uiText("当前生效路由表")} ({peersData.routes?.length || 0})</div>
                <table className="table">
                  <thead>
                    <tr>
                      <th>{uiText("目标网段 / 虚拟 IP")}</th>
                      <th>{uiText("类型")}</th>
                      <th>{uiText("下一跳节点")}</th>
                      <th>{uiText("冲突与代理绕过状态")}</th>
                    </tr>
                  </thead>
                  <tbody>
                    {(peersData.routes || []).map((rt, idx) => (
                      <tr key={idx}>
                        <td className="mono" style={{ color: '#38bdf8' }}>
                          {rt.cidr}
                        </td>
                        <td>
                          {rt.is_mapped ? (
                            <span className="pill pill-amber">{uiText("NETMAP 映射 (")}{rt.orig_cidr})</span>
                          ) : (
                            <span className="pill pill-green">{uiText("直达路由")}</span>
                          )}
                        </td>
                        <td>
                          {rt.owner_name} (<span className="mono">{rt.owner_vip}</span>)
                        </td>
                        <td>
                          {rt.raw_conflict_skipped ? (
                            <span className="pill pill-amber">{uiText("原网段与本机冲突，仅使用映射网段")}</span>
                          ) : !macConsole && (
                            <span className="pill pill-green">{uiText("已自动绕过 Clash 代理")}</span>
                          )}
                        </td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
            </>
          )}

          {/* ==================== TAB 6: ADMIN MANAGEMENT ==================== */}
          {tab === 'admin' && status?.is_admin && (
            <>
              <div className="page-header">
                <div>
                  <div className="page-title">{uiText("网络管理 (管理员)")}</div>
                  <div className="page-subtitle">
                    {uiText("签发预分配 IP 邀请许可、审批入网、设置接收方防火墙规则、多管理员授权与吊销")}
                  </div>
                </div>
              </div>

              {(() => {
                const pendingSubs = [];
                (peersData.members || []).forEach((m) =>
                  (m.subnets || []).forEach((s, idx) => {
                    if (!s.approved) pendingSubs.push({ m, s, idx });
                  })
                );
                if (!pendingSubs.length) return null;
                return (
                  <div className="card" style={{ borderColor: 'rgba(251, 191, 36, 0.45)' }}>
                    <div className="card-title">
                      {uiText("待审核网段分享")} <span className="pill pill-amber">{pendingSubs.length}</span>
                    </div>
                    {!status?.network?.subnet_require_approval && (
                      <p style={{ fontSize: 12, color: 'var(--text-muted)', marginBottom: 8 }}>
                        {uiText("当前已关闭“网段需审核”，以下网段已直接生效；批准仅用于记录。")}
                      </p>
                    )}
                    <table className="table">
                      <thead>
                        <tr>
                          <th>{uiText("申请设备")}</th>
                          <th>{uiText("原网段")}</th>
                          <th>{uiText("映射网段")}</th>
                          <th>{uiText("操作")}</th>
                        </tr>
                      </thead>
                      <tbody>
                        {pendingSubs.map(({ m, s, idx }) => (
                          <tr key={`${m.node_pk}-${idx}`}>
                            <td>
                              {m.name} (<span className="mono">{m.vip}</span>)
                            </td>
                            <td className="mono">{s.cidr}</td>
                            <td className="mono">{s.map || '-'}</td>
                            <td style={{ display: 'flex', gap: 6 }}>
                              <button className="btn btn-primary btn-sm" onClick={() => handleReviewSubnet(m, idx, true)}>
                                {uiText("批准")}
                              </button>
                              <button className="btn btn-danger btn-sm" onClick={() => handleReviewSubnet(m, idx, false)}>
                                {uiText("拒绝")}
                              </button>
                            </td>
                          </tr>
                        ))}
                      </tbody>
                    </table>
                  </div>
                );
              })()}

              <div className="grid-2">
                <div className="card">
                  <div className="card-title">{uiText("签发邀请码 (orbnet2-)")}</div>
                  <form onSubmit={handleGenerateInvite}>
                    <div className="grid-2" style={{ marginBottom: 0 }}>
                      <div className="form-group">
                        <label className="form-label">{uiText("预分配设备名")}</label>
                        <input
                          className="input"
                          placeholder={uiText("如 WIN-LAPTOP")}
                          value={inviteForm.name}
                          onChange={(e) => setInviteForm({ ...inviteForm, name: e.target.value })}
                        />
                      </div>
                      <div className="form-group">
                        <label className="form-label">{uiText("预分配虚拟 IP (留空自动分配)")}</label>
                        <input
                          className="input mono"
                          placeholder={uiText("如 100.96.0.10")}
                          value={inviteForm.vip}
                          onChange={(e) => setInviteForm({ ...inviteForm, vip: e.target.value })}
                        />
                      </div>
                    </div>
                    <div className="grid-2" style={{ marginBottom: 0 }}>
                      <div className="form-group">
                        <label className="form-label">{uiText("有效时长 (小时)")}</label>
                        <input
                          type="number"
                          className="input"
                          value={inviteForm.valid_hours}
                          onChange={(e) => setInviteForm({ ...inviteForm, valid_hours: e.target.value })}
                        />
                      </div>
                      <div className="form-group">
                        <label className="form-label">{uiText("可用次数")}</label>
                        <input
                          type="number"
                          className="input"
                          value={inviteForm.max_uses}
                          onChange={(e) => setInviteForm({ ...inviteForm, max_uses: e.target.value })}
                        />
                      </div>
                    </div>
                    <div className="switch-row" style={{ marginBottom: 12 }}>
                      <span>{uiText("入网后需管理员手动点“批准”才放行全网互访")}</span>
                      <input
                        type="checkbox"
                        checked={inviteForm.require_approval}
                        onChange={(e) => setInviteForm({ ...inviteForm, require_approval: e.target.checked })}
                      />
                    </div>
                    <button type="submit" className="btn btn-primary" style={{ width: '100%' }}>
                      {uiText("生成签名邀请码")}
                    </button>
                  </form>

                  {generatedInvite && (
                    <div style={{ marginTop: 14 }}>
                      <div className="code-box">{generatedInvite}</div>
                      <button
                        className="btn btn-sm"
                        onClick={() => copyText(generatedInvite, uiText('邀请码已复制，请通过私密渠道发送'))}
                      >
                        <Copy size={13} /> {uiText("复制邀请码")}
                      </button>
                    </div>
                  )}
                </div>

                <div className="card">
                  <div className="card-title">{uiText("全局安全设置与多管理员授权 (需根密钥/恢复码)")}</div>
                  <div className="switch-row">
                    <span>{uiText("默认允许成员之间全部端口互访 (Default Allow)")}</span>
                    <input
                      type="checkbox"
                      checked={!!status.network?.default_allow}
                      onChange={async (e) => {
                        await api.updateSettings({ default_allow: e.target.checked });
                        notify(uiText('全局默认访问策略已签名同步'));
                        refreshAll();
                      }}
                    />
                  </div>
                  <div className="switch-row">
                    <span>{uiText("允许节点间 UDP 打洞直连 (关闭则强制走中转)")}</span>
                    <input
                      type="checkbox"
                      checked={!!status.network?.allow_direct}
                      onChange={async (e) => {
                        await api.updateSettings({ allow_direct: e.target.checked });
                        notify(uiText('直连策略已更新'));
                        refreshAll();
                      }}
                    />
                  </div>
                  <div className="switch-row" style={{ marginBottom: 14 }}>
                    <span>{uiText("成员分享网关网段需管理员批准")}</span>
                    <input
                      type="checkbox"
                      checked={!!status.network?.subnet_require_approval}
                      onChange={async (e) => {
                        await api.updateSettings({ subnet_require_approval: e.target.checked });
                        notify(uiText('网段审批策略已更新'));
                        refreshAll();
                      }}
                    />
                  </div>

                  <div style={{ borderTop: '1px solid var(--border)', paddingTop: 12 }}>
                    <div style={{ fontSize: 13, fontWeight: 600, marginBottom: 8 }}>
                      {uiText("管理员证书列表 (")}{peersData.admins?.length || 0})
                    </div>
                    {(peersData.admins || []).map((a) => (
                      <div className="switch-row" key={a.admin_pk}>
                        <div>
                          <strong>{a.name}</strong>{' '}
                          <span className="mono" style={{ fontSize: 11.5, color: 'var(--text-muted)' }}>
                            ({a.admin_pk.slice(0, 14)}...)
                          </span>{' '}
                          {a.revoked ? (
                            <span className="pill pill-red">{uiText("已吊销")}</span>
                          ) : (
                            <span className="pill pill-green">{uiText("有效")}</span>
                          )}
                        </div>
                        {!a.revoked && a.admin_pk !== status.my_admin_pk && (
                          <button
                            className="btn btn-danger btn-sm"
                            onClick={async () => {
                              const res = await api.manageAdmins({
                                action: 'revoke',
                                admin_pk: a.admin_pk,
                                recovery_code: adminMgr.recovery_code
                              });
                              if (res.ok) {
                                notify(uiText('已吊销该管理员并自动重签其名下成员证书'));
                                refreshAll();
                              } else {
                                notify(uiText('需要根密钥或输入恢复码才能吊销管理员'));
                              }
                            }}
                          >
                            {uiText("吊销并重签")}
                          </button>
                        )}
                      </div>
                    ))}

                    <div style={{ display: 'flex', gap: 6, marginTop: 10 }}>
                      <input
                        className="input mono"
                        placeholder={uiText("新管理员 Ed25519 公钥 hex")}
                        value={adminMgr.admin_pk}
                        onChange={(e) => setAdminMgr({ ...adminMgr, admin_pk: e.target.value })}
                      />
                      <input
                        className="input"
                        style={{ width: 130 }}
                        placeholder={uiText("备注名")}
                        value={adminMgr.name}
                        onChange={(e) => setAdminMgr({ ...adminMgr, name: e.target.value })}
                      />
                      <button
                        className="btn btn-sm"
                        onClick={async () => {
                          const res = await api.manageAdmins({
                            action: 'add',
                            admin_pk: adminMgr.admin_pk.trim(),
                            name: adminMgr.name || 'Co-Admin',
                            recovery_code: adminMgr.recovery_code.trim()
                          });
                          if (res.ok) {
                            setAdminMgr({ ...adminMgr, admin_pk: '', name: '' });
                            notify(uiText('已用根密钥签发新管理员证书'));
                            refreshAll();
                          } else {
                            notify(uiText('签发失败：本机无根密钥时请填写 orbroot1- 恢复码'));
                          }
                        }}
                      >
                        {uiText("授权")}
                      </button>
                    </div>
                    {!status.has_root_key && (
                      <input
                        className="input mono"
                        style={{ marginTop: 8 }}
                        placeholder={uiText("本机未存根密钥，请在此粘贴 orbroot1- 恢复码以管理管理员")}
                        value={adminMgr.recovery_code}
                        onChange={(e) => setAdminMgr({ ...adminMgr, recovery_code: e.target.value })}
                      />
                    )}
                  </div>
                </div>
              </div>

              <div className="card">
                <div className="card-title">{uiText("入网登记与待批准记录 (")}{peersData.enrollments?.length || 0})</div>
                {(peersData.enrollments || []).length === 0 ? (
                  <div style={{ color: 'var(--text-dim)', fontSize: 13 }}>{uiText("暂无入网登记记录")}</div>
                ) : (
                  <table className="table">
                    <thead>
                      <tr>
                        <th>{uiText("设备名")}</th>
                        <th>{uiText("预分配 VIP")}</th>
                        <th>{uiText("节点公钥")}</th>
                        <th>{uiText("状态")}</th>
                        <th>{uiText("操作")}</th>
                      </tr>
                    </thead>
                    <tbody>
                      {peersData.enrollments.map((en) => (
                        <tr key={`${en.ticket_id}:${en.node_pk}`}>
                          <td>{en.name}</td>
                          <td className="mono">{en.vip}</td>
                          <td className="mono">{en.node_pk.slice(0, 16)}...</td>
                          <td>
                            {en.conflict_suspended ? (
                              <span className="pill pill-red">
                                <AlertTriangle size={12} /> {uiText("邀请码泄露冲突（已自动暂停）")}
                              </span>
                            ) : en.promoted ? (
                              <span className="pill pill-green">
                                <CheckCircle2 size={12} /> {uiText("已转正签发证书")}
                              </span>
                            ) : (
                              <span className="pill pill-amber">{uiText("待管理员批准")}</span>
                            )}
                          </td>
                          <td>
                            {!en.promoted && (
                              <div style={{ display: 'flex', gap: 6 }}>
                                <button
                                  className="btn btn-primary btn-sm"
                                  onClick={async () => {
                                    await api.approveEnrollment(en.node_pk);
                                    notify(`${uiText("已批准 ")}${en.name}${uiText(" 并签发正式成员证书")}`);
                                    refreshAll();
                                  }}
                                >
                                  {uiText("批准转正")}
                                </button>
                                <button
                                  className="btn btn-danger btn-sm"
                                  onClick={async () => {
                                    await api.kickMember(en.node_pk, 'rejected enrollment');
                                    notify(uiText('已吊销该入网公钥'));
                                    refreshAll();
                                  }}
                                >
                                  {uiText("拒绝并吊销")}
                                </button>
                              </div>
                            )}
                          </td>
                        </tr>
                      ))}
                    </tbody>
                  </table>
                )}
              </div>
            </>
          )}

          {/* ==================== TAB 7: LOGS & SETTINGS ==================== */}
          {tab === 'connections' && (
            <>
              <div className="page-header"><div className="page-title">{uiText('连接设置')}</div></div>
              <TcpRelay config={status?.tcpRelay} online={daemonOnline} refresh={refreshAll} />
            </>
          )}
          {tab === 'experiments' && (
            <>
              <div className="page-header">
                <div className="page-title">{uiText('实验功能')}</div>
              </div>
              <section className="card" style={{ padding: 22 }}>
                <label style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 12 }}>
                  <strong>{uiText('备用端口')} · IPv4 UDP</strong>
                  <input type="checkbox" role="switch" className="status-switch"
                    disabled={!daemonOnline || experimentBusy || typeof status?.alternate_enabled !== 'boolean'}
                    checked={!!status?.alternate_enabled} onChange={e => changeAlternate(e.target.checked)} />
                </label>
                <p role="status" style={{ margin: '14px 0' }}>
                  {!daemonOnline ? uiText('守护进程离线') : experimentBusy ? uiText('正在保存')
                    : typeof status?.alternate_enabled !== 'boolean' ? uiText('请更新组网内核')
                    : !status.alternate_enabled ? uiText('已关闭')
                    : status.alternate_state === 'active' ? uiText('正在使用备用端口')
                    : status.alternate_state === 'probing' ? uiText('正在验证备用路径')
                    : uiText('已开启，等待符合条件的中转连接')}
                </p>
                <p className="page-subtitle">{uiText('直连多次失败时尝试另一个端口。验证期间保留中转，仅对验证成功的设备切换。')}</p>
                <p className="page-subtitle">{uiText('设置保存在本机，重启后仍生效。关闭会释放备用端口，连接可能短暂中断。')}</p>
              </section>

            </>
          )}

          {tab === 'logs' && (
            <>
              <div className="page-header">
                <div>
                  <div className="page-title">{uiText("实时日志与系统设置")}</div>
                  <div className="page-subtitle">{macConsole ? uiText('查看组网运行日志、管理员公钥申请及本地连接') : uiText('查看 orbnetd 组网与 Clash 联动运行日志、管理员公钥申请及本地连接配置')}</div>
                </div>
                {status?.joined && (
                  <button
                    className="btn btn-danger btn-sm"
                    onClick={async () => {
                      if (window.confirm(uiText('确定退出当前组网并清除本机网络状态吗？'))) {
                        await api.leaveNetwork();
                        setTab('overview');
                        notify(uiText('已退出当前组网'));
                        refreshAll();
                      }
                    }}
                  >
                    <LogOut size={14} /> {uiText("退出组网")}
                  </button>
                )}
              </div>

              <div className="grid-2">
                <div className="card">
                  <div className="card-title">{uiText("本地守护进程 IPC 连接")}</div>
                  {macConsole ? <code className="mono">{window.location.origin}</code> : <div style={{ display: 'flex', gap: 8 }}>
                    <input
                      className="input mono"
                      value={ipcInput}
                      onChange={(e) => setIpcInput(e.target.value)}
                      placeholder={uiText("默认 41642")}
                    />
                    <button
                      className="btn btn-primary btn-sm"
                      onClick={() => {
                        setIpcPort(ipcInput);
                        notify(`${uiText("已切换 IPC 端口至 ")}${ipcInput}`);
                        refreshAll();
                      }}
                    >
                      {uiText("切换节点端口")}
                    </button>
                  </div>}
                </div>

                <div className="card">
                  <div className="card-title">{uiText("升级本机为协同管理员")}</div>
                  <p style={{ fontSize: 12, color: 'var(--text-muted)', marginBottom: 8 }}>
                    {uiText("生成本机专属 Ed25519 管理员公钥后，发给持有根密钥/恢复码的设备在“网络管理”页点击授权即可成为多管理员之一。")}
                  </p>
                  <div style={{ display: 'flex', gap: 8, alignItems: 'center' }}>
                    <button
                      className="btn btn-sm"
                      onClick={async () => {
                        const res = await api.generateAdminKey();
                        if (res.ok) {
                          setMyCandidateAdminPk(res.admin_pk);
                          copyText(res.admin_pk, uiText('本机管理员公钥已生成并复制'));
                        }
                      }}
                    >
                      {uiText("生成并复制本机管理员公钥")}
                    </button>
                    {(myCandidateAdminPk || status?.my_admin_pk) && (
                      <span className="mono" style={{ fontSize: 11.5, color: '#93c5fd' }}>
                        {(myCandidateAdminPk || status?.my_admin_pk).slice(0, 20)}...
                      </span>
                    )}
                  </div>
                </div>
              </div>

              <div className="card">
                <div style={{ display: 'flex', gap: 12, flexWrap: 'wrap', alignItems: 'center' }}>
                  <strong>{uiText("组网 Debug")}</strong>
                  <span style={{ color: 'var(--text-muted)', fontSize: 12, flex: 1 }}>
                    {!debug ? uiText('当前守护进程未提供调试开关') : debug.enabled
                      ? (debug.until ? `${uiText("采样中，")}${new Date(debug.until).toLocaleTimeString()}${uiText(" 自动关闭")}` :
                        debug.persistent ? uiText('持续采样中，重启后仍生效') : uiText('采样中，随守护进程启动'))
                      : uiText('已关闭')}
                  </span>
                  {!debug?.persistent && (
                    <button className="btn btn-sm" disabled={!debug || debugBusy || !daemonOnline}
                      onClick={() => changeDebug(!debug.enabled, false)}>
                      {debug?.enabled ? uiText('停止采样') : uiText('临时开启 10 分钟')}
                    </button>
                  )}
                  <label style={{ display: 'flex', alignItems: 'center', gap: 8, fontSize: 13 }}>
                    {uiText("持续开启 Debug")}
                    <input type="checkbox" role="switch" className="status-switch"
                      disabled={typeof debug?.persistent !== 'boolean' || debugBusy || !daemonOnline}
                      checked={!!debug?.persistent} onChange={e => changeDebug(e.target.checked, true)} />
                  </label>
                </div>
                <p style={{ color: 'var(--text-muted)', fontSize: 12, marginTop: 8 }}>
                  {uiText("记录候选、路径选择、握手和中转。显示最近 128 条日志，含 IP 与端口，分享前请脱敏。")}
                </p>
                <div style={{ display: 'flex', gap: 12, flexWrap: 'wrap', alignItems: 'center', marginTop: 12 }}>
                  <input className="input mono" style={{ flex: 1, minWidth: 160 }} value={logQuery}
                    onChange={e => setLogQuery(e.target.value)} placeholder={uiText("筛选 IP、节点 ID 或关键词")} />
                  <button className="btn btn-sm" aria-pressed={debugOnly} onClick={() => setDebugOnly(!debugOnly)}>
                    {debugOnly ? uiText('显示全部级别') : uiText('只看 Debug')}
                  </button>
                  <button className="btn btn-sm" disabled={!visibleLogs.length}
                    onClick={() => copyText(visibleLogs.map(l =>
                      `${new Date(l.ts_ms).toISOString()} [${l.level}] ${l.msg}`).join('\n'), uiText('已复制筛选结果，分享前请检查 IP 和端口'))}>
                    {uiText("复制")} {visibleLogs.length} {uiText("条")}
                  </button>
                </div>
              </div>
              <div className="log-box">
                {visibleLogs.length === 0 ? (
                  <div style={{ color: 'var(--text-dim)' }}>{uiText("暂无日志输出...")}</div>
                ) : (
                  visibleLogs.map((l, idx) => (
                    <div key={idx}>
                      <span style={{ color: 'var(--text-dim)' }}>
                        [{new Date(l.ts_ms).toLocaleTimeString()}.{String(l.ts_ms % 1000).padStart(3, '0')}]
                      </span>{' '}
                      <span
                        style={{
                          color:
                            l.level === 'ERROR'
                              ? '#f87171'
                              : l.level === 'WARN'
                              ? '#fbbf24'
                              : '#38bdf8',
                          fontWeight: 600
                        }}
                      >
                        [{l.level}]
                      </span>{' '}
                      <span>{l.msg}</span>
                    </div>
                  ))
                )}
              </div>
            </>
          )}
        </main>
      </div>

      {/* ==================== MODAL 1: ADVANCED REMOTE SUBSCRIPTION / DEEPLINK ==================== */}
      {subModalOpen && (
        <div className="modal-backdrop">
          <div className="modal-box">
            <div className="card-title" style={{ fontSize: 16 }}>
              <Globe size={18} color="#3b82f6" /> {uiText("导入远程 Clash 订阅或协议深链")}
            </div>
            <form onSubmit={handleAdvancedSubSubmit}>
              <div className="form-group">
                <label className="form-label">{uiText("配置名称 (留空则按响应头或域名自动命名)")}</label>
                <input
                  className="input"
                  placeholder={uiText("例如 主力香港订阅")}
                  value={subForm.name}
                  onChange={(e) => setSubForm({ ...subForm, name: e.target.value })}
                />
              </div>
              <div className="form-group">
                <label className="form-label">{uiText("订阅 URL 或 clash://install-config?... 链接")}</label>
                <textarea
                  className="textarea"
                  rows={3}
                  placeholder={uiText("https://... 或 clash://install-config?url=...")}
                  value={subForm.url}
                  onChange={(e) => setSubForm({ ...subForm, url: e.target.value })}
                  required
                />
              </div>
              <div className="grid-2" style={{ marginBottom: 0 }}>
                <div className="form-group">
                  <label className="form-label">{uiText("请求 User-Agent")}</label>
                  <select
                    className="select"
                    value={subForm.user_agent}
                    onChange={(e) => setSubForm({ ...subForm, user_agent: e.target.value })}
                  >
                    <option value="clash-verge/v2.0.2 mihomo/1.19.35">{uiText("Clash Verge Rev / Mihomo (推荐)")}</option>
                    <option value="ClashMetaForAndroid/2.11.2.Meta">{uiText("Clash.Meta (通用 Meta 参数)")}</option>
                    <option value="ClashForWindows/0.20.39">Clash for Windows</option>
                    <option value="v2rayN/6.45">{uiText("v2rayN (拉取 Base64 节点列表自动转换)")}</option>
                  </select>
                </div>
                <div className="form-group">
                  <label className="form-label">{uiText("定时自动更新间隔")}</label>
                  <select
                    className="select"
                    value={subForm.update_interval_min}
                    onChange={(e) => setSubForm({ ...subForm, update_interval_min: Number(e.target.value) })}
                  >
                    <option value={0}>{uiText("仅手动更新")}</option>
                    <option value={60}>{uiText("每 1 小时")}</option>
                    <option value={360}>{uiText("每 6 小时 (默认)")}</option>
                    <option value={720}>{uiText("每 12 小时")}</option>
                    <option value={1440}>{uiText("每 24 小时")}</option>
                  </select>
                </div>
              </div>
              <div className="switch-row" style={{ marginBottom: 14 }}>
                <span>{uiText("通过当前运行中的本地 Clash 代理拉取此订阅")}</span>
                <input
                  type="checkbox"
                  checked={subForm.use_proxy_for_sub}
                  onChange={(e) => setSubForm({ ...subForm, use_proxy_for_sub: e.target.checked })}
                />
              </div>
              <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 10 }}>
                <button type="button" className="btn" onClick={() => setSubModalOpen(false)}>
                  {uiText("取消")}
                </button>
                <button type="submit" className="btn btn-primary" disabled={importBusy}>
                  {importBusy ? uiText('正在拉取...') : uiText('导入并启用')}
                </button>
              </div>
            </form>
          </div>
        </div>
      )}

      {/* ==================== MODAL 2: BATCH NODE SHARE LINKS / BASE64 CONVERTER ==================== */}
      {linksModalOpen && (
        <div className="modal-backdrop">
          <div className="modal-box">
            <div className="card-title" style={{ fontSize: 16 }}>
              <Link2 size={18} color="#c084fc" /> {uiText("节点分享链接 / Base64 批量离线转换导入")}
            </div>
            <p style={{ fontSize: 12, color: 'var(--text-muted)', marginBottom: 12, lineHeight: 1.55 }}>
              {uiText("支持每行一条")} <code className="mono">vless://</code>{uiText("（含 REALITY / Vision）、")}
              <code className="mono">vmess://</code>、<code className="mono">trojan://</code>、
              <code className="mono">ss://</code>、<code className="mono">hy2://</code> / <code className="mono">hysteria2://</code>、
              <code className="mono">tuic://</code>、<code className="mono">socks5://</code> {uiText("或整段 Base64 订阅内容，全程本机离线转换，不经过任何第三方转换服务器。")}
            </p>
            <form onSubmit={handleShareLinksSubmit}>
              <div className="form-group">
                <label className="form-label">{uiText("生成配置档案名称")}</label>
                <input
                  className="input"
                  placeholder={uiText("例如 自建 VLESS-REALITY 节点组")}
                  value={linksForm.name}
                  onChange={(e) => setLinksForm({ ...linksForm, name: e.target.value })}
                />
              </div>
              <div className="form-group">
                <label className="form-label">{uiText("节点链接列表或 Base64 文本")}</label>
                <textarea
                  className="textarea"
                  style={{ height: 200 }}
                  placeholder={uiText('vless://uuid@server:443?security=reality&sni=...&pbk=...#香港01\ntrojan://pass@server:443?sni=...#日本02\nhy2://pass@server:8443?sni=...#新加坡03')}
                  value={linksForm.content}
                  onChange={(e) => setLinksForm({ ...linksForm, content: e.target.value })}
                  required
                />
              </div>
              <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 10 }}>
                <button type="button" className="btn" onClick={() => setLinksModalOpen(false)}>
                  {uiText("取消")}
                </button>
                <button type="submit" className="btn btn-primary" disabled={importBusy}>
                  {importBusy ? uiText('转换中...') : uiText('离线转换并导入')}
                </button>
              </div>
            </form>
          </div>
        </div>
      )}

      {/* ==================== MODAL 3: PROFILE YAML EDITOR ==================== */}
      {yamlEditorModal && (
        <div className="modal-backdrop">
          <div className="modal-box" style={{ width: 720 }}>
            <div className="card-title" style={{ fontSize: 16 }}>
              <FileCode2 size={18} color="#38bdf8" /> {uiText("编辑配置档案 ·")} {yamlEditorModal.name}
            </div>
            <textarea
              className="textarea"
              style={{ height: 390 }}
              value={yamlEditorModal.yaml}
              onChange={(e) => setYamlEditorModal({ ...yamlEditorModal, yaml: e.target.value })}
            />
            <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 10, marginTop: 14 }}>
              <button className="btn" onClick={() => setYamlEditorModal(null)}>
                {uiText("取消")}
              </button>
              <button className="btn btn-primary" onClick={handleSaveEditorModal}>
                {uiText("保存并热重载")}
              </button>
            </div>
          </div>
        </div>
      )}

      {/* ==================== MODAL 4: PROFILE PROPERTIES ==================== */}
      {metaModal && (
        <div className="modal-backdrop">
          <div className="modal-box">
            <div className="card-title" style={{ fontSize: 16 }}>
              <Edit3 size={18} color="#60a5fa" /> {uiText("编辑配置档案属性")}
            </div>
            <div className="form-group">
              <label className="form-label">{uiText("显示名称")}</label>
              <input
                className="input"
                value={metaModal.name}
                onChange={(e) => setMetaModal({ ...metaModal, name: e.target.value })}
              />
            </div>
            {metaModal.type === 'remote' && (
              <>
                <div className="form-group">
                  <label className="form-label">{uiText("订阅链接 URL")}</label>
                  <input
                    className="input mono"
                    value={metaModal.url || ''}
                    onChange={(e) => setMetaModal({ ...metaModal, url: e.target.value })}
                  />
                </div>
                <div className="form-group">
                  <label className="form-label">{uiText("请求 User-Agent")}</label>
                  <input
                    className="input mono"
                    value={metaModal.user_agent || ''}
                    onChange={(e) => setMetaModal({ ...metaModal, user_agent: e.target.value })}
                  />
                </div>
                <div className="form-group">
                  <label className="form-label">{uiText("自动更新间隔 (分钟，0=不自动更新)")}</label>
                  <input
                    type="number"
                    className="input"
                    value={metaModal.update_interval_min || 0}
                    onChange={(e) =>
                      setMetaModal({ ...metaModal, update_interval_min: Number(e.target.value) })
                    }
                  />
                </div>
                <div className="switch-row" style={{ marginBottom: 14 }}>
                  <span>{uiText("通过本地 Clash 代理更新此订阅")}</span>
                  <input
                    type="checkbox"
                    checked={!!metaModal.use_proxy_for_sub}
                    onChange={(e) =>
                      setMetaModal({ ...metaModal, use_proxy_for_sub: e.target.checked })
                    }
                  />
                </div>
              </>
            )}
            <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 10 }}>
              <button className="btn" onClick={() => setMetaModal(null)}>
                {uiText("取消")}
              </button>
              <button
                className="btn btn-primary"
                onClick={async () => {
                  const res = await api.updateClashProfileMeta(metaModal);
                  if (res.ok) {
                    setClashStatus(res);
                    setMetaModal(null);
                    notify(uiText('配置属性已更新'));
                  }
                }}
              >
                {uiText("保存属性")}
              </button>
            </div>
          </div>
        </div>
      )}

      {/* ==================== MODAL 5: ROOT RECOVERY CODE ==================== */}
      {recoveryModal && (
        <div className="modal-backdrop">
          <div className="modal-box">
            <div className="card-title" style={{ fontSize: 17 }}>
              <ShieldCheck size={20} color="#fbbf24" /> {uiText("请立即保存组网根密钥恢复码")}
            </div>
            <div className="alert-warn">
              <strong>{uiText("根私钥是整个去中心化组网的最高信任根：")}</strong>
              {uiText("用于授权新管理员或在管理员设备丢失时吊销旧管理员。建议复制后离线妥善保管，切勿在公开渠道发送。")}
            </div>
            <div className="code-box">{recoveryModal}</div>
            <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 10, marginTop: 16 }}>
              <button
                className="btn"
                onClick={() => copyText(recoveryModal, uiText('恢复码已复制，请离线妥善保存'))}
              >
                <Copy size={14} /> {uiText("复制恢复码")}
              </button>
              <button className="btn btn-primary" onClick={() => setRecoveryModal('')}>
                {uiText("我已安全保存")}
              </button>
            </div>
          </div>
        </div>
      )}

      {/* ==================== MODAL 6: MEMBER ACL & SUBNET APPROVAL ==================== */}
      {editingMember && (
        <div className="modal-backdrop">
          <div className="modal-box">
            <div className="card-title" style={{ fontSize: 16 }}>
              {uiText("成员访问规则与网段审批 ·")} {editingMember.name} ({editingMember.vip})
            </div>
            <p style={{ fontSize: 12, color: 'var(--text-muted)', marginBottom: 12 }}>
              {uiText("访问规则由管理员签名写入成员证书，在接收方解密后写入虚拟网卡前强制过滤（直连和中转均生效，发送方无法绕过）。")}
            </p>

            <div className="form-group">
              <label className="form-label">{uiText("设备备注名称")}</label>
              <input
                className="input"
                value={editingMember.name}
                onChange={(e) => setEditingMember({ ...editingMember, name: e.target.value })}
              />
            </div>

            <div style={{ fontWeight: 600, fontSize: 13, margin: '12px 0 6px' }}>{uiText("接收方访问规则 (ACL)")}</div>
            <div style={{ display: 'flex', gap: 6, marginBottom: 10 }}>
              <select
                className="select"
                style={{ width: 88 }}
                value={newRule.allow ? 'allow' : 'deny'}
                onChange={(e) => setNewRule({ ...newRule, allow: e.target.value === 'allow' })}
              >
                <option value="deny">{uiText("拒绝")}</option>
                <option value="allow">{uiText("允许")}</option>
              </select>
              <input
                className="input mono"
                placeholder={uiText("来源 IP/* 如 *")}
                value={newRule.src}
                onChange={(e) => setNewRule({ ...newRule, src: e.target.value })}
              />
              <select
                className="select"
                style={{ width: 90 }}
                value={newRule.proto}
                onChange={(e) => setNewRule({ ...newRule, proto: e.target.value })}
              >
                <option value="*">{uiText("全部")}</option>
                <option value="tcp">TCP</option>
                <option value="udp">UDP</option>
                <option value="icmp">ICMP</option>
              </select>
              <input
                type="number"
                className="input mono"
                style={{ width: 90 }}
                placeholder={uiText("端口(0=全)")}
                value={newRule.port_start}
                onChange={(e) => {
                  const p = Number(e.target.value);
                  setNewRule({ ...newRule, port_start: p, port_end: p });
                }}
              />
              <button
                className="btn btn-sm"
                onClick={() =>
                  setEditingMember({
                    ...editingMember,
                    rules: [...(editingMember.rules || []), { ...newRule }]
                  })
                }
              >
                {uiText("添加")}
              </button>
            </div>

            {(editingMember.rules || []).map((r, idx) => (
              <div className="switch-row" key={idx}>
                <span className="mono" style={{ fontSize: 12.5 }}>
                  <span className={r.allow ? 'pill pill-green' : 'pill pill-red'}>
                    {r.allow ? uiText('允许') : uiText('拒绝')}
                  </span>{' '}
                  {uiText("来源")} {r.src} {uiText("· 协议")} {r.proto.toUpperCase()} {uiText("· 端口")}{' '}
                  {r.port_start > 0 ? `${r.port_start}-${r.port_end}` : uiText('全部')}
                </span>
                <button
                  className="btn btn-danger btn-sm"
                  onClick={() =>
                    setEditingMember({
                      ...editingMember,
                      rules: editingMember.rules.filter((_, i) => i !== idx)
                    })
                  }
                >
                  {uiText("删除")}
                </button>
              </div>
            ))}

            {(editingMember.subnets || []).length > 0 && (
              <>
                <div style={{ fontWeight: 600, fontSize: 13, margin: '14px 0 6px' }}>{uiText("分享网段审批")}</div>
                {editingMember.subnets.map((s, idx) => (
                  <div className="switch-row" key={idx}>
                    <span className="mono">
                      {s.cidr} {s.map ? `→ ${s.map}` : ''}
                    </span>
                    <label style={{ display: 'flex', alignItems: 'center', gap: 6, fontSize: 12.5 }}>
                      <input
                        type="checkbox"
                        checked={!!s.approved}
                        onChange={(e) => {
                          const next = [...editingMember.subnets];
                          next[idx] = { ...next[idx], approved: e.target.checked };
                          setEditingMember({ ...editingMember, subnets: next });
                        }}
                      />
                      {uiText("批准启用")}
                    </label>
                  </div>
                ))}
              </>
            )}

            <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 10, marginTop: 18 }}>
              <button className="btn" onClick={() => setEditingMember(null)}>
                {uiText("取消")}
              </button>
              <button className="btn btn-primary" onClick={handleSaveMemberRules}>
                {uiText("签名并发布证书")}
              </button>
            </div>
          </div>
        </div>
      )}

      {toast && <div className="toast">{toast}</div>}
    </div>
  );
}
