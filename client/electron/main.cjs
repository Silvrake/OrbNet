const { app, BrowserWindow, Tray, Menu, nativeImage, shell } = require('electron');
const path = require('path');
const fs = require('fs');
const http = require('http');
const { spawn } = require('child_process');

let mainWindow = null;
let tray = null;
let daemonProc = null;
let isQuitting = false;
let activeIpcPort = parseInt(process.env.ORBNET_IPC_PORT || '41642', 10);

const DATA_DIR = process.env.ORBNET_DATA_DIR || path.join(app.getPath('userData'), 'mesh_data');

function probeModernDaemon(port) {
  return new Promise((resolve) => {
    const req = http.get(`http://127.0.0.1:${port}/api/clash/status`, { timeout: 700 }, (res) => {
      let raw = '';
      res.setEncoding('utf8');
      res.on('data', (chunk) => {
        if (raw.length < 65536) raw += chunk;
      });
      res.on('end', () => {
        if (res.statusCode === 200) {
          try {
            const j = JSON.parse(raw);
            if (j && Number(j.ipc_max_body_mb) >= 32 && Array.isArray(j.profiles)) {
              resolve('modern');
              return;
            }
          } catch (_) {}
        }
        resolve('outdated');
      });
    });
    req.on('error', () => resolve('none'));
    req.on('timeout', () => {
      req.destroy();
      resolve('none');
    });
  });
}

function requestGracefulShutdown(port) {
  return new Promise((resolve) => {
    const req = http.request(
      { hostname: '127.0.0.1', port, path: '/api/daemon/shutdown', method: 'POST', timeout: 500 },
      (res) => {
        res.resume();
        resolve();
      }
    );
    req.on('error', () => resolve());
    req.on('timeout', () => {
      req.destroy();
      resolve();
    });
    req.end('{}');
  });
}

function findDaemonBinary() {
  const candidates = [
    path.join(process.resourcesPath || '', 'orbnetd.exe'),
    path.join(__dirname, '..', '..', 'bin', 'orbnetd.exe'),
    path.join(__dirname, '..', '..', 'build', 'orbnetd.exe'),
    path.join(__dirname, '..', 'orbnetd.exe')
  ];
  for (const p of candidates) {
    if (fs.existsSync(p)) return p;
  }
  return null;
}

async function ensureDaemonStarted() {
  let state = await probeModernDaemon(activeIpcPort);
  if (state === 'modern') {
    return;
  }
  if (state === 'outdated') {
    await requestGracefulShutdown(activeIpcPort);
    await new Promise((r) => setTimeout(r, 350));
    state = await probeModernDaemon(activeIpcPort);
    while (state === 'outdated') {
      activeIpcPort += 1;
      state = await probeModernDaemon(activeIpcPort);
      if (state === 'modern') return;
    }
  }

  const bin = findDaemonBinary();
  if (!bin) {
    console.warn('orbnetd.exe not found; waiting for external daemon');
    return;
  }
  fs.mkdirSync(DATA_DIR, { recursive: true });
  daemonProc = spawn(bin, ['--data-dir', DATA_DIR, '--ipc-port', String(activeIpcPort)], {
    cwd: path.dirname(bin),
    windowsHide: true,
    stdio: 'ignore'
  });
  daemonProc.on('exit', () => {
    daemonProc = null;
  });

  for (let i = 0; i < 30; i++) {
    if ((await probeModernDaemon(activeIpcPort)) === 'modern') break;
    await new Promise((r) => setTimeout(r, 120));
  }
}

function createTrayIcon() {
  const size = 16;
  const buf = Buffer.alloc(size * size * 4);
  for (let y = 0; y < size; y++) {
    for (let x = 0; x < size; x++) {
      const dx = x - 7.5;
      const dy = y - 7.5;
      const dist = Math.sqrt(dx * dx + dy * dy);
      const idx = (y * size + x) * 4;
      if (dist <= 6.8) {
        buf[idx] = 246;
        buf[idx + 1] = 130;
        buf[idx + 2] = 59;
        buf[idx + 3] = dist > 5.8 ? 160 : 255;
      }
    }
  }
  return nativeImage.createFromBitmap(buf, { width: size, height: size });
}

function createWindow() {
  mainWindow = new BrowserWindow({
    width: 1180,
    height: 770,
    minWidth: 960,
    minHeight: 640,
    title: 'OrbNet',
    backgroundColor: '#0f1420',
    titleBarStyle: 'hidden',
    titleBarOverlay: {
      color: '#131926',
      symbolColor: '#94a3b8',
      height: 38
    },
    webPreferences: {
      contextIsolation: true,
      nodeIntegration: false
    }
  });

  const devUrl = process.env.ORBNET_DEV_URL;
  const distIndex = path.join(__dirname, '..', 'dist', 'index.html');

  if (devUrl) {
    mainWindow.loadURL(`${devUrl}?ipc=${activeIpcPort}`);
  } else {
    mainWindow.loadFile(distIndex, { query: { ipc: String(activeIpcPort) } });
  }

  mainWindow.webContents.setWindowOpenHandler(({ url }) => {
    shell.openExternal(url);
    return { action: 'deny' };
  });

  mainWindow.on('close', (e) => {
    if (!isQuitting && tray) {
      e.preventDefault();
      mainWindow.hide();
    }
  });
}

function extractDeepLinkArg(argv) {
  for (const arg of argv || []) {
    if (
      typeof arg === 'string' &&
      (arg.startsWith('clash://') || arg.startsWith('mihomo://') || arg.startsWith('orbnet://'))
    ) {
      return arg;
    }
  }
  return null;
}

function forwardDeepLinkToDaemon(port, deepLink) {
  const payload = JSON.stringify({ kind: 'deeplink', url: deepLink, activate: true });
  const req = http.request(
    {
      hostname: '127.0.0.1',
      port,
      path: '/api/clash/profiles/import',
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
        'Content-Length': Buffer.byteLength(payload)
      },
      timeout: 15000
    },
    (res) => res.resume()
  );
  req.on('error', () => {});
  req.end(payload);
}

const gotLock = app.requestSingleInstanceLock();
if (!gotLock) {
  app.quit();
} else {
  app.on('second-instance', (_event, commandLine) => {
    if (mainWindow) {
      if (mainWindow.isMinimized()) mainWindow.restore();
      mainWindow.show();
      mainWindow.focus();
    }
    const dl = extractDeepLinkArg(commandLine);
    if (dl) {
      forwardDeepLinkToDaemon(activeIpcPort, dl);
    }
  });
}

app.whenReady().then(async () => {
  if (!app.isDefaultProtocolClient('orbnet')) {
    app.setAsDefaultProtocolClient('orbnet');
  }
  await ensureDaemonStarted();
  const initialDl = extractDeepLinkArg(process.argv);
  if (initialDl) {
    forwardDeepLinkToDaemon(activeIpcPort, initialDl);
  }
  createWindow();

  try {
    tray = new Tray(createTrayIcon());
    tray.setToolTip('OrbNet 去中心化组网 + Clash 代理');
    const menu = Menu.buildFromTemplate([
      {
        label: '显示 OrbNet 主界面',
        click: () => {
          if (mainWindow) {
            mainWindow.show();
            mainWindow.focus();
          }
        }
      },
      { type: 'separator' },
      {
        label: '退出 OrbNet (关闭组网与 Clash)',
        click: async () => {
          isQuitting = true;
          if (daemonProc) {
            await requestGracefulShutdown(activeIpcPort);
          }
          app.quit();
        }
      }
    ]);
    tray.setContextMenu(menu);
    tray.on('double-click', () => {
      if (mainWindow) {
        mainWindow.show();
        mainWindow.focus();
      }
    });
  } catch (err) {
    console.warn('Tray init skipped:', err.message);
  }
});

app.on('before-quit', () => {
  isQuitting = true;
  if (daemonProc) {
    try {
      daemonProc.kill();
    } catch (_) {}
    daemonProc = null;
  }
});

app.on('window-all-closed', () => {
  if (process.platform !== 'darwin' && isQuitting) {
    app.quit();
  }
});
