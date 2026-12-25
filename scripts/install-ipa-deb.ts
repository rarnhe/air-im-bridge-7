import { type ChildProcess, spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import net from 'node:net';
import path from 'node:path';
import process from 'node:process';

const IPA_FILENAME = 'ImagentBridge.ipa';
const DEB_FILENAME = 'com.local.imagentbridge_1.0.0_iphoneos-arm.deb';
const DAEMON_LABEL = 'com.local.messagebulletindaemon';

interface CliOptions {
  host: string;
  port: number;
  user: string;
  udid?: string;
  skipIpa: boolean;
  skipDeb: boolean;
  help: boolean;
}

function printHelp(): void {
  console.log(`Usage: node install-ipa-deb.ts [options]

Install ${IPA_FILENAME} (USB via ideviceinstaller) and ${DEB_FILENAME} (SSH/SCP over USB iproxy or LAN) onto a jailbroken iOS 7 arm64 device.

Options:
  --host <ip>      SSH host (default: 127.0.0.1 via USB iproxy; or IOS_SSH_HOST)
  --port <port>    SSH port (default: 2222 for 127.0.0.1, 22 otherwise; or IOS_SSH_PORT)
  --user <user>    SSH user (default: root; or IOS_SSH_USER)
  --udid <udid>    Target USB device UDID (optional; or IOS_UDID)
  --skip-ipa       Skip installing ${IPA_FILENAME}
  --skip-deb       Skip installing ${DEB_FILENAME}
  -h, --help       Show this help message`);
}

function parseArgs(argv: string[]): CliOptions {
  const envHost = process.env.IOS_SSH_HOST?.trim() || '127.0.0.1';
  const envPort = process.env.IOS_SSH_PORT?.trim();
  const opts: CliOptions = {
    host: envHost,
    port: envPort ? Number.parseInt(envPort, 10) : envHost === '127.0.0.1' || envHost === 'localhost' ? 2222 : 22,
    user: process.env.IOS_SSH_USER?.trim() || 'root',
    udid: process.env.IOS_UDID?.trim() || undefined,
    skipIpa: false,
    skipDeb: false,
    help: false
  };

  let explicitPort = Boolean(envPort);
  for (let i = 0; i < argv.length; i++) {
    const arg = argv[i];
    switch (arg) {
      case '-h':
      case '--help':
        opts.help = true;
        break;
      case '--skip-ipa':
        opts.skipIpa = true;
        break;
      case '--skip-deb':
        opts.skipDeb = true;
        break;
      case '--host': {
        const val = argv[++i];
        if (!val) throw new Error('Missing value for --host');
        opts.host = val;
        if (!explicitPort) {
          opts.port = val === '127.0.0.1' || val === 'localhost' ? 2222 : 22;
        }
        break;
      }
      case '--port': {
        const val = argv[++i];
        if (!val) throw new Error('Missing value for --port');
        const parsed = Number.parseInt(val, 10);
        if (!Number.isInteger(parsed) || parsed <= 0 || parsed > 65535) {
          throw new Error(`Invalid port: ${val}`);
        }
        opts.port = parsed;
        explicitPort = true;
        break;
      }
      case '--user': {
        const val = argv[++i];
        if (!val) throw new Error('Missing value for --user');
        opts.user = val;
        break;
      }
      case '--udid': {
        const val = argv[++i];
        if (!val) throw new Error('Missing value for --udid');
        opts.udid = val;
        break;
      }
      default:
        throw new Error(`Unknown argument: ${arg}`);
    }
  }

  return opts;
}

function resolveArtifactPaths(): { dir: string; ipaPath: string; debPath: string } {
  const scriptDir = import.meta.dirname;
  const fallbackDir = path.join(scriptDir, '..', 'dist');

  for (const candidateDir of [scriptDir, fallbackDir]) {
    const ipaPath = path.join(candidateDir, IPA_FILENAME);
    const debPath = path.join(candidateDir, DEB_FILENAME);
    if (fs.existsSync(ipaPath) && fs.existsSync(debPath)) {
      return { dir: candidateDir, ipaPath, debPath };
    }
  }

  throw new Error(
    `Cannot find ${IPA_FILENAME} and ${DEB_FILENAME} in either "${scriptDir}" or "${fallbackDir}". Run "npm run build:ios7" first.`
  );
}

function commandExists(cmd: string): boolean {
  const probeCmd = process.platform === 'win32' ? 'where.exe' : 'which';
  const res = spawnSync(probeCmd, [cmd], { stdio: 'ignore' });
  return res.status === 0;
}

function runChecked(cmd: string, args: string[], label: string): void {
  const res = spawnSync(cmd, args, { stdio: 'inherit' });
  if (res.error) {
    throw new Error(`${label} failed to launch "${cmd}": ${res.error.message}`);
  }
  if (res.status !== 0) {
    throw new Error(`${label} failed with exit code ${res.status ?? 1}`);
  }
}

function isTcpPortOpen(host: string, port: number, timeoutMs = 400): Promise<boolean> {
  return new Promise((resolve) => {
    const socket = net.createConnection({ host, port });
    const done = (open: boolean): void => {
      socket.removeAllListeners();
      socket.destroy();
      resolve(open);
    };
    socket.setTimeout(timeoutMs);
    socket.once('connect', () => done(true));
    socket.once('timeout', () => done(false));
    socket.once('error', () => done(false));
  });
}

async function waitForTcpPort(host: string, port: number, maxWaitMs: number): Promise<boolean> {
  const deadline = Date.now() + maxWaitMs;
  while (Date.now() < deadline) {
    if (await isTcpPortOpen(host, port, 300)) {
      return true;
    }
    await new Promise((r) => setTimeout(r, 200));
  }
  return false;
}

async function startIproxyIfNeeded(host: string, port: number, udid?: string): Promise<ChildProcess | null> {
  const isLoopback = host === '127.0.0.1' || host === 'localhost';
  if (!isLoopback) {
    return null;
  }
  if (await isTcpPortOpen(host, port)) {
    console.log(`[usb] Reusing existing tunnel on ${host}:${port}.`);
    return null;
  }
  if (!commandExists('iproxy')) {
    throw new Error(
      `Port ${host}:${port} is not listening and "iproxy" was not found on PATH. Install libimobiledevice/iproxy or pass --host <iPad_LAN_IP>.`
    );
  }

  const args = udid ? ['-u', udid, `${port}`, '22'] : [`${port}`, '22'];
  console.log(`[usb] Starting iproxy ${args.join(' ')}...`);
  const child = spawn('iproxy', args, { stdio: 'ignore' });

  const ready = await waitForTcpPort(host, port, 5000);
  if (!ready) {
    child.kill();
    throw new Error(`Timed out waiting for iproxy on ${host}:${port}. Ensure iPad is unlocked and trusted over USB.`);
  }
  return child;
}

function installIpa(ipaPath: string, udid?: string): void {
  if (!commandExists('ideviceinstaller')) {
    console.warn('[warn] "ideviceinstaller" not found on PATH; skipping automatic IPA install.');
    console.warn(`       Install manually via AppSync Unified + Filza / 爱思助手: ${ipaPath}`);
    return;
  }
  const args = udid ? ['-u', udid, '-i', ipaPath] : ['-i', ipaPath];
  console.log(`==> Installing IPA via ideviceinstaller: ${ipaPath}`);
  runChecked('ideviceinstaller', args, 'ideviceinstaller');
}

function installDeb(debPath: string, host: string, port: number, user: string): void {
  for (const tool of ['scp', 'ssh']) {
    if (!commandExists(tool)) {
      throw new Error(`Required OpenSSH tool "${tool}" not found on PATH.`);
    }
  }

  const remoteTmp = `/tmp/${DEB_FILENAME}`;
  const sshCommon = ['-o', 'StrictHostKeyChecking=no', '-o', 'UserKnownHostsFile=/dev/null'];
  const target = `${user}@${host}`;

  console.log(`==> Copying DEB to ${target}:${remoteTmp} (port ${port})...`);
  runChecked('scp', [...sshCommon, '-P', String(port), debPath, `${target}:${remoteTmp}`], 'scp');

  const remoteScript = [
    'export PATH="/usr/sbin:/usr/bin:/sbin:/bin:$PATH"',
    `dpkg -i "${remoteTmp}"`,
    `rm -f "${remoteTmp}"`,
    `launchctl list | grep -F "${DAEMON_LABEL}"`
  ].join(' && ');

  console.log(`==> Installing DEB and verifying ${DAEMON_LABEL} on device...`);
  runChecked('ssh', [...sshCommon, '-p', String(port), target, remoteScript], 'ssh');
}

async function main(): Promise<void> {
  const opts = parseArgs(process.argv.slice(2));
  if (opts.help) {
    printHelp();
    return;
  }

  const { ipaPath, debPath } = resolveArtifactPaths();
  console.log(`==> Using artifacts:\n    IPA: ${ipaPath}\n    DEB: ${debPath}`);

  if (!opts.skipIpa) {
    installIpa(ipaPath, opts.udid);
  }

  if (!opts.skipDeb) {
    const iproxyChild = await startIproxyIfNeeded(opts.host, opts.port, opts.udid);
    try {
      installDeb(debPath, opts.host, opts.port, opts.user);
    } finally {
      if (iproxyChild && !iproxyChild.killed) {
        iproxyChild.kill();
      }
    }
  }

  console.log('[PASS] iOS 7 IPA & DEB installation completed.');
}

main().catch((err: unknown) => {
  console.error(err instanceof Error ? err.message : err);
  process.exitCode = 1;
});
