export const macConsole = typeof __ORBNET_MAC_CONSOLE__ !== 'undefined' && __ORBNET_MAC_CONSOLE__;
const params = new URLSearchParams(window.location.search);
const urlPort = params.get('ipc');
if (urlPort) {
  localStorage.setItem('orbnet_ipc_port', urlPort);
}
const initialPort = urlPort || localStorage.getItem('orbnet_ipc_port') || '41642';

let baseUrl = macConsole ? window.location.origin : `http://127.0.0.1:${initialPort}`;

export function getIpcPort() {
  return baseUrl.split(':').pop();
}

export function setIpcPort(port) {
  if (macConsole) return;
  const clean = String(port).trim() || '41642';
  localStorage.setItem('orbnet_ipc_port', clean);
  baseUrl = `http://127.0.0.1:${clean}`;
}

async function req(method, path, body) {
  const opts = {
    method,
    headers: macConsole
      ? { 'Content-Type': 'application/json', 'X-OrbNet-Console': '1' }
      : { 'Content-Type': 'application/json' }
  };
  if (body !== undefined) {
    opts.body = JSON.stringify(body);
  }
  const res = await fetch(`${baseUrl}${path}`, opts);
  const data = await res.json();
  if (!res.ok && !data.error && !data.message) {
    throw new Error(`HTTP ${res.status}`);
  }
  return data;
}

export const api = {
  // OrbNet Decentralized Mesh APIs
  getStatus: () => req('GET', '/api/status'),
  getPeers: () => req('GET', '/api/peers'),
  getLogs: () => req('GET', '/api/logs'),
  setTcpRelay: config => req('POST', '/api/experiments/tcp-relay', config),
  setAlternate: enabled => req('POST', '/api/experiments/alternate-ipv4', { enabled }),
  setDebug: (enabled, persistent = false) => req('POST', '/api/logs/debug', { enabled, persistent }),
  createNetwork: (payload) => req('POST', '/api/network/create', payload),
  joinNetwork: (payload) => req('POST', '/api/network/join', payload),
  leaveNetwork: () => req('POST', '/api/network/leave', {}),
  setMeshConnected: (connected) => req('POST', '/api/network/connection', { connected }),
  createInvite: (payload) => req('POST', '/api/invite/create', payload),
  updateCaps: (payload) => req('POST', '/api/caps', payload),
  approveEnrollment: (node_pk) => req('POST', '/api/admin/approve', { node_pk }),
  kickMember: (node_pk, reason) => req('POST', '/api/admin/kick', { node_pk, reason }),
  updateMember: (payload) => req('POST', '/api/admin/member-update', payload),
  updateSettings: (payload) => req('POST', '/api/admin/settings', payload),
  generateAdminKey: () => req('POST', '/api/admin/keygen', {}),
  manageAdmins: (payload) => req('POST', '/api/admin/manage-admins', payload),
  pingPeer: (node_pk, vip) => req('POST', '/api/ping', { node_pk, vip }),

  // Clash (Mihomo) Core, Multi-Profile & 6-in-1 Import APIs
  getClashStatus: () => req('GET', '/api/clash/status'),
  updateClashSettings: (payload) => req('POST', '/api/clash/settings', payload),
  getClashProfile: (id = '') =>
    req('GET', id ? `/api/clash/profile?id=${encodeURIComponent(id)}` : '/api/clash/profile'),
  saveClashProfile: (id, user_yaml) => req('POST', '/api/clash/profile', { id, user_yaml }),
  importClashProfile: (payload) => req('POST', '/api/clash/profiles/import', payload),
  refreshClashProfile: (id) => req('POST', '/api/clash/profiles/refresh', { id }),
  activateClashProfile: (id) => req('POST', '/api/clash/profiles/activate', { id }),
  updateClashProfileMeta: (payload) => req('POST', '/api/clash/profiles/update-meta', payload),
  deleteClashProfile: (id) => req('POST', '/api/clash/profiles/delete', { id }),
  openClashProfilesDir: () => req('POST', '/api/clash/open-dir', {}),
  getClashProxies: () => req('GET', '/api/clash/proxies'),
  selectClashProxy: (group, name) => req('POST', '/api/clash/select', { group, name }),
  testClashDelay: (name) => req('POST', '/api/clash/delay', { name }),
  getClashConnections: () => req('GET', '/api/clash/connections'),
  closeClashConnections: () => req('POST', '/api/clash/close-connections', {})
};
