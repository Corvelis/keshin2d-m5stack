import { spawn } from 'node:child_process';
import { mkdir, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';
import { addRigCapture, captureRig } from './capture_rig.mjs';

const [source, output, ...options] = process.argv.slice(2);
const rigOnly = options.includes('--rig-only');
const motionOnly = options.includes('--motion-only');
const modelOption = options.find(option => option.startsWith('--model='));
const modelName = modelOption ? modelOption.slice('--model='.length) : 'chiwa';
if (!source || !output || !/^[a-z0-9_-]+$/i.test(modelName) || (rigOnly && motionOnly)) {
  console.error('Usage: node tools/capture.mjs KESHIN2D_CHECKOUT OUTPUT [--model=NAME] [--rig-only|--motion-only]');
  process.exit(2);
}

const root = path.resolve(source);
const origin = 'https://keshin2d.test';
const chromePath = process.env.KESHIN_CHROME ||
  (process.platform === 'darwin' ? '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome' : 'google-chrome');
const profile = await mkdtemp(path.join(os.tmpdir(), 'keshin-capture-'));
const chrome = spawn(chromePath, [
  '--headless', '--remote-debugging-pipe', '--no-first-run', '--use-mock-keychain',
  '--disable-background-networking', '--disable-sync', '--disable-component-update',
  '--disable-crash-reporter', '--no-proxy-server', '--host-resolver-rules=MAP * ~NOTFOUND',
  '--ignore-gpu-blocklist', '--enable-unsafe-swiftshader', '--user-data-dir=' + profile,
  'about:blank',
], { stdio: ['ignore', 'ignore', 'pipe', 'pipe', 'pipe'] });

let sequence = 0;
let incoming = '';
let stderr = '';
const pending = new Map();
const pageErrors = [];
const assetErrors = [];
const browserExited = new Promise(resolve => {
  chrome.once('exit', resolve);
  chrome.once('error', error => {
    stderr += error.message;
    resolve();
  });
});

const send = (method, params = {}, sessionId) => {
  const id = ++sequence;
  return new Promise((resolve, reject) => {
    const timer = setTimeout(() => {
      pending.delete(id);
      reject(new Error('No response to ' + method));
    }, 12000);
    pending.set(id, message => {
      clearTimeout(timer);
      if (message.error) reject(new Error(method + ': ' + message.error.message));
      else resolve(message.result);
    });
    chrome.stdio[3].write(JSON.stringify({ id, method, params, sessionId }) + '\0');
  });
};

// Serve the static checkout over the DevTools pipe. The browser needs no
// local server, network access, camera, microphone, or existing profile.
const poseHook = '\nlet captureExpressionTime = 1000;\nwindow.captureKeshinPose = (pose, ms, dt, capture) => {' +
  'Object.assign(cur, pose); skipDraw = !capture; render(ms, dt);' +
  'return capture ? view.toDataURL("image/png") : null; };\n' +
  'window.captureKeshinExpression = (name, pose, voice, vowel) => {' +
  'setExpr(name); const preset = EXPR[name];' +
  'for (const key of EX_KEYS) ex[key] = preset[key] || 0;' +
  'for (const key of ["eyeMul", "eyeMulR", "eyeMulL", "mouthWidth"]) ex[key] = preset[key] ?? 1;' +
  'for (const part of parts) if (part.diff) diffW[part.diff] = (preset.diffs || []).includes(part.diff) ? 1 : 0;' +
  'const key = vowel || (preset.mouth?.a ? \"o\" : \"a\");' +
  'for (const c of [\"a\", \"i\", \"u\", \"e\", \"o\"]) kmVow[c] = c === key ? 1 : 0;' +
  'kmVow.vol = voice;' +
  'return captureKeshinPose(pose, captureExpressionTime += 0.0001, 0.000001, true); };\n' +
  `window.keshinMotion = () => {
    skipDraw = true;
    const frequency = 60;
    const frames = Math.round(ACT_LEN * frequency);
    const warm = Math.ceil(ACT_LEN * 120);
    const scale = view.height / (2 * VIEW.half);
    const results = [];
    for (let tick = 0; tick < warm + frames * 2; tick++) {
      step(tick * 1000 / 120, tick === 0 ? 0.001 : 1 / 120);
      if (tick < warm || (tick - warm) % 2) continue;
      const vowel = ['a', 'i', 'u', 'e', 'o'].findIndex(key => kmVow[key] > 0.5) + 1;
      results.push([cur.yaw, cur.pitch, Math.atan2(pose.sr, pose.cr), pose.oy * scale,
                    cur.gazeX, cur.gazeY, cur.eyeR, cur.eyeL, kmVow.vol, vowel, exprName]);
    }
    return { frequency, duration: ACT_LEN, results };
  };
  `;


const expressionLabels = new Map([
  ['通常', 'Neutral'], ['にこ', 'Smile'], ['笑顔', 'Laugh'], ['照れ', 'Shy'],
  ['怒り', 'Angry'], ['びっくり', 'Surprise'], ['困り', 'Worried'], ['ウインク', 'Wink'],
  ['閉じ目', 'Eyes Shut'], ['蔑む', 'Scorn'], ['青ざめ', 'Pale'], ['ハート', 'Heart'],
  ['キラキラ', 'Sparkle'], ['ぐるぐる', 'Dizzy'], ['闇', 'Dark'], ['ω', 'Omega'],
  ['てへ', 'Tehe'], ['わーい', 'Yay'], ['にしし', 'Grin'], ['にやり', 'Smirk'],
  ['ぽかん', 'Blank'], ['ジト目', 'Side-eye'],
]);

async function serve(message) {
  const { requestId, request } = message.params;
  const url = new URL(request.url);
  const pathname = decodeURIComponent(url.pathname);
  const file = path.resolve(root, '.' + pathname);
  const types = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.json': 'application/json', '.png': 'image/png' };
  const reply = (method, params) => send(method, { requestId, ...params }, message.sessionId);
  if (url.origin !== origin || !file.startsWith(root + path.sep) ||
      !(pathname === '/index.html' || /^\/(js|models)\//.test(pathname))) {
    await reply('Fetch.failRequest', { errorReason: 'BlockedByClient' });
    return;
  }
  try {
    let body = await readFile(file);
    if (pathname === '/js/avatar.js') body = Buffer.from(addRigCapture(body.toString() + poseHook));
    await reply('Fetch.fulfillRequest', {
      responseCode: 200,
      responseHeaders: [{ name: 'Content-Type', value: types[path.extname(file)] }],
      body: body.toString('base64'),
    });
  } catch (error) {
    assetErrors.push(pathname + ': ' + error.message);
    await reply('Fetch.failRequest', { errorReason: 'Failed' });
  }
}

chrome.stderr.on('data', data => { stderr = (stderr + data).slice(-4000); });
chrome.stdio[3].on('error', error => { stderr += error.message; });
chrome.stdio[4].setEncoding('utf8');
chrome.stdio[4].on('data', data => {
  incoming += data;
  let end;
  while ((end = incoming.indexOf('\0')) >= 0) {
    const message = JSON.parse(incoming.slice(0, end));
    incoming = incoming.slice(end + 1);
    if (message.id) {
      pending.get(message.id)?.(message);
      pending.delete(message.id);
    } else if (message.method === 'Fetch.requestPaused') {
      void serve(message).catch(error => assetErrors.push(error.message));
    } else if (message.method === 'Runtime.exceptionThrown') {
      pageErrors.push(message.params.exceptionDetails.exception?.description ?? message.params.exceptionDetails.text);
    }
  }
});

try {
  const { product } = await Promise.race([
    send('Browser.getVersion'),
    browserExited.then(() => { throw new Error('Chrome exited at startup'); }),
  ]);
  console.log(product);
  const { targetId } = await send('Target.createTarget', { url: 'about:blank' });
  const { sessionId } = await send('Target.attachToTarget', { targetId, flatten: true });
  const cmd = (method, params) => send(method, params, sessionId);
  async function evaluate(expression) {
    const result = await cmd('Runtime.evaluate', { expression, returnByValue: true });
    if (result.exceptionDetails) throw new Error(result.exceptionDetails.exception?.description ?? result.exceptionDetails.text);
    return result.result.value;
  }
  await cmd('Page.enable');
  await cmd('Runtime.enable');
  await cmd('Fetch.enable', { patterns: [{ urlPattern: '*' }] });
  await cmd('Page.addScriptToEvaluateOnNewDocument', { source: [
    'window.requestAnimationFrame = () => 1;',
    'let rng = 12345;',
    'Math.random = () => { rng = (Math.imul(rng, 1664525) + 1013904223) >>> 0; return rng / 4294967296; };',
  ].join('\n') });

  const targets = [['stopwatch', 320, 336, 0.90, 745], ['cores3', 224, 208, 0.97, 665]];
  for (const [device, width, height, zoom, centerY] of targets) {
    const dir = path.join(output, device);
    await mkdir(dir, { recursive: true });
    await cmd('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: 1, mobile: false });
    const viewer = origin + '/index.html?model=' + modelName + '&ui=0&bg=transparent&target=' + device +
        (modelName === 'chiwa' ? '&zoom=' + zoom + '&cy=' + centerY : '');
    async function openViewer(params) {
      await cmd('Page.navigate', { url: viewer + '&' + params });
      for (let attempt = 0; attempt < 240; attempt++) {
        if (await evaluate('Boolean(window.startKeshinRig && document.querySelector("#view").width === ' + width + ')')) return;
        if (pageErrors.length || assetErrors.length) break;
        await delay(100);
      }
      throw new Error('Model load failed for ' + device);
    }
    if (!motionOnly) {
      // The mouth and eyes become independent textures for Live.
      await openViewer('mode=manual&yaw=0&link=0');
      await captureRig(dir, evaluate, expressionLabels);
    }
    if (rigOnly) continue;

    await openViewer('mode=demo');
    // Save the original animation's numeric controls for the embedded rig.
    const motion = await evaluate('window.keshinMotion()');
    await writeFile(path.join(dir, 'motion.json'), JSON.stringify(motion));
    console.log(device + ': ' + motion.results.length + ' pose keys for the original ' +
                motion.duration.toFixed(2) + ' s script');
  }
} catch (error) {
  console.error(error.message, ...pageErrors, ...assetErrors, stderr);
  process.exitCode = 1;
} finally {
  if (chrome.exitCode === null && chrome.signalCode === null) {
    await Promise.race([send('Browser.close').catch(() => {}), delay(1500)]);
    await Promise.race([browserExited, delay(1000)]);
    if (chrome.exitCode === null && chrome.signalCode === null) chrome.kill();
  }
  await browserExited;
  await rm(profile, { recursive: true, force: true });
}
