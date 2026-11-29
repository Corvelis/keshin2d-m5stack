import { writeFile } from 'node:fs/promises';
import path from 'node:path';

// Run alongside avatar.js so the export uses the model's own draw order,
// part geometry, clipping and expression keys.
export function addRigCapture(source) {
  const drawLoop = '  for (const d of draws) {\n    if (d.mouth)';
  if (!source.includes(drawLoop)) throw new Error('Unrecognized Keshin2D renderer');
  return source.replace(drawLoop, '  for (const d of draws) {\n' +
    '    if (rigPass && (rigGroup(d) !== rigPass || rigOverBrow(d))) continue;\n    if (d.mouth)') + rigHook;
}

const rigHook = String.raw`
let rigPass = 0;
let rigLayers = [];
const rigNeutral = { yaw: 0, pitch: 0, roll: 0, bodyX: 0, gazeX: 0, gazeY: 0, eyeR: 1, eyeL: 1, mouthOpen: 0 };
function rigGroup(d) {
  if (d.mouth) return 1;
  if (d.keyEye) return d.keyEye === 'R' ? 2 : 3;
  const p = d.p;
  if (p.L.path === '頭/顔/眉毛') return p.L.name.endsWith('R') ? 4 : 5;
  if (p.L.path === '頭/顔/瞳R' || p.sel2 === EYE_R) return 2;
  if (p.L.path === '頭/顔/瞳L' || p.sel2 === EYE_L) return 3;
  return 0;
}
const rigOverBrow = d => rigGroup(d) >= 4 && Boolean(d.alpha);
const rigTransforms = [null, mouth.group, eyes.R.group, eyes.L.group, brows.R, brows.L];
const hasPortraitParts = MODEL_NAME === 'airogu';

window.startKeshinRig = (names) => {
  if ((model.jawPitch && typeof OUTLINE === 'undefined') ||
      (model.facePerspective && typeof FACE_PERSPECTIVE === 'undefined')) {
    throw new Error('Apply assets/airogu/jaw-pitch.patch to the Keshin2D checkout before export');
  }
  idle = false;
  USER.body = USER.sway = USER.puru = 0;
  tune.browBounce = 0;
  const seen = new Set();
  const all = (1 << names.length) - 1;
  const scale = view.height / (2 * VIEW.half);
  rigLayers = [];
  for (const d of draws) {
    const group = rigGroup(d);
    const over = rigOverBrow(d);
    if (group) {
      if (seen.has(group) && !over) continue;
      seen.add(group);
      const flags = (over ? 8 : 0) | (group === 1 ? 2 : 0);
      rigLayers.push({ group, flags, show: all, opacity: 1, motion: 1 });
      continue;
    }
    const part = d.p, L = part.L;
    if (L.opacity === 0 || (L.hidden && !part.diff)) continue;
    let show = all;
    if (part.diff) {
      show = 0;
      for (const [i, name] of names.entries()) {
        const preset = EXPR[name];
        const active = (preset.diffs || []).includes(part.diff) || (part.diff === '赤面' && preset.cheek);
        if (active) show |= 1 << i;
      }
      if (!show) continue;
    }
    const flags = (part === pFace ? 1 : 0) | (part.sel1 === FACE ? 2 : 0) | (L.blend === 'multiply' ? 4 : 0);
    // Retain extra texture detail for subpixel motion near the outline.
    const textureScale = scale * 1.30;
    const w = Math.max(2, Math.ceil(L.w * textureScale));
    const h = Math.max(2, Math.ceil(L.h * textureScale));
    const cols = Math.ceil(L.w * scale / 7) + 1, rows = Math.ceil(L.h * scale / 7) + 1;
    let motion = /^(頭\/|後ろ髪|結び髪|表情差分)/.test(L.path) ? 1 : 0;
    if (L.name.startsWith('後房') || (hasPortraitParts && /^後ろ髪1[RL]$/.test(L.name))) motion = 2;
    if (L.name === 'アホ毛') motion = 3;
    if (L.name.startsWith('ピアス') || L.name.startsWith('うさ耳')) motion = 4;
    const layer = { group, flags, show, opacity: L.opacity, w, h, cols, rows, motion, part };
    if (hasPortraitParts && L.name === '首') {
      // Match Keshin2D's neck deformation: the top responds to head tilt,
      // and the base stays anchored in the collar.
      layer.motion = 5;
      layer.anchors = Array.from({length: cols * rows}, (_, j) => {
        const y = L.y + L.h * Math.floor(j / cols) / (rows - 1);
        const follow = .55 * (1 - sstep(1060, 1300, y));
        return [Math.round(255 * follow), 0];
      });
    }
    rigLayers.push(layer);
  }
  return {
    layers: rigLayers.map(({ part, ...layer }) => layer),
    overBrow: names.map(name => Math.round(32 * 0.92 * (EXPR[name].browShow || 0))),
    pivot: [(PIV[0] - VIEW.cx) * scale + view.width / 2, (PIV[1] - VIEW.cy) * scale + view.height / 2],
  };
};

window.keshinRigTexture = (i) => {
  const layer = rigLayers[i];
  const canvas = document.createElement('canvas');
  canvas.width = layer.w;
  canvas.height = layer.h;
  const ctx = canvas.getContext('2d');
  ctx.imageSmoothingQuality = 'high';
  ctx.drawImage(layer.part.L.img, 0, 0, layer.w, layer.h);
  return canvas.toDataURL('image/png');
};

function openSpeechMouth(mouth, level) {
  const { cur, K, names } = mouth;
  const width = cur.xb - cur.xa;
  const neutralWidth = K.closed.xb - K.closed.xa;
  const gaps = cur.U.map((upper, i) => Math.max(0, cur.Lo[i] - upper));
  const largestGap = Math.max(...gaps);
  const alreadyOpen = mouth.openAmt >= 0.5 && largestGap > 0;
  const opening = level * (model.voiceMouthOpenScale ?? 1) * Math.min(neutralWidth * 0.24, width * 0.46) /
      (alreadyOpen ? 1 + largestGap / width : 1);

  if (!alreadyOpen) {
    const middle = Math.floor(cur.U.length / 2);
    const last = cur.U.length - 1;
    const corners = (cur.U[0] + cur.Lo[0] + cur.U[last] + cur.Lo[last]) / 4;
    const arch = (cur.U[middle] + cur.Lo[middle]) / 2 - corners;
    // Use a plain interior for pursed and tense mouths. The resting curves
    // still determine the outline, including uneven corners and waves.
    const interior = K[width < neutralWidth * 0.7 || arch < neutralWidth * 0.05 ? 'u' : 'a'];
    if (interior?.open) for (const name of names) K[name].wi = K[name] === interior ? 1 : 0;
  } else if (K.grin?.wi > 0 && K.e?.open) {
    // The painted grin is mostly teeth. Reveal the inner mouth as the jaw
    // opens, while keeping the grin's outline and lifted corners.
    const interior = K.grin.wi * level;
    K.grin.wi -= interior;
    K.e.wi += interior;
  }

  for (let i = 0; i < gaps.length; i++) {
    const t = i / (gaps.length - 1);
    // Open lips around the original center line. Painted open shapes keep
    // their own opening profile.
    const profile = alreadyOpen ? gaps[i] / largestGap : Math.pow(4 * t * (1 - t), 0.85);
    const halfGap = opening * profile / 2;
    cur.U[i] -= halfGap;
    cur.Lo[i] += halfGap;
  }
}

window.keshinRigFeature = (name, group, patch, voice, vowel) => {
  rigPass = group;
  const speech = group === 1 && voice > 0 && !vowel && keyMouth;
  const updateMouth = speech ? keyMouth.update : null;
  if (speech) keyMouth.update = () => {
    updateMouth();
    openSpeechMouth(keyMouth, Math.min(voice * 1.2, 1));
  };
  let png;
  try {
    png = captureKeshinExpression(name, { ...rigNeutral, ...patch }, speech ? 0 : voice, vowel);
  } finally {
    if (speech) keyMouth.update = updateMouth;
    rigPass = 0;
  }
  const w = view.width, h = view.height;
  const data = new Uint8Array(w * h * 4);
  gl.readPixels(0, 0, w, h, gl.RGBA, gl.UNSIGNED_BYTE, data);
  let left = w, top = h, right = 0, bottom = 0;
  for (let y = 0, a = 3; y < h; y++) for (let x = 0; x < w; x++, a += 4) {
    if (data[a] === 0) continue;
    left = Math.min(left, x); right = Math.max(right, x + 1);
    top = Math.min(top, h - y - 1); bottom = Math.max(bottom, h - y);
  }
  return { png, bounds: right ? [left, top, right, bottom] : null };
};

window.keshinRigGeometry = (x, y, rectangles) => {
  rigPass = 0;
  captureKeshinExpression('通常', { ...rigNeutral, yaw: 24*x, pitch: -(y < 0 ? 16 : 23)*y }, 0);
  const step = 2 * VIEW.half / view.height;
  const sceneX = VIEW.cx - view.width * step / 2, sceneY = VIEW.cy - view.height * step / 2;
  const out = [0, 0];
  const vertices = [];
  for (const layer of rigLayers) {
    const { group, part } = layer;
    let ax, ay, w, h, cols, rows, transform;
    if (group) {
      const [left, top, right, bottom] = rectangles[group];
      ax = sceneX + left * step; ay = sceneY + top * step;
      w = (right - left) * step; h = (bottom - top) * step;
      cols = group === 1 ? 5 : 3; rows = 2;
      transform = rigTransforms[group].apply;
    } else {
      ({ x: ax, y: ay, w, h } = part.L);
      ({ cols, rows } = layer);
      transform = part.deform;
    }
    const coords = [];
    for (let r = 0; r < rows; r++) for (let c = 0; c < cols; c++) {
      transform(ax + w * c / (cols - 1), ay + h * r / (rows - 1), out);
      coords.push(Math.round((out[0] - sceneX) * 16 / step), Math.round((out[1] - sceneY) * 16 / step));
    }
    vertices.push(coords);
  }
  return vertices;
};
`;

const gazeColumns = 5;
const gazeRows = 3;
const blinks = 4;
const mouths = 5;

function variants(group) {
  if (group === 1) {
    const volume = Array.from({ length: mouths + 1 }, (_, i) => [{}, i / (1.2 * mouths)]);
    const vowels = ['a', 'i', 'u', 'e', 'o'].flatMap(vowel => [[{}, 0.38, vowel], [{}, 0.76, vowel]]);
    return [...volume, ...vowels];
  }
  const poses = [];
  for (let y = 0; y < gazeRows; y++) {
    const columns = group >= 4 ? 1 : gazeColumns;
    for (let x = 0; x < columns; x++) {
      poses.push([{ gazeX: columns === 1 ? 0 : x / 2 - 1, gazeY: y - 1 }, 0]);
    }
  }
  for (let i = 1; i <= blinks; i++) poses.push([{ eyeR: 1 - i / blinks, eyeL: 1 - i / blinks }, 0]);
  return poses;
}

export async function captureRig(dir, evaluate, labels) {
  const js = JSON.stringify;
  const names = await evaluate('Array.from(document.querySelectorAll("#exprs button[data-name]"), b => b.dataset.name)');
  const selected = [...labels].filter(([name]) => names.includes(name));
  if (selected.length !== labels.size) throw new Error('Missing expression presets');
  const { layers, overBrow, pivot } = await evaluate('startKeshinRig(' + js(selected.map(([name]) => name)) + ')');
  const groupBounds = [null, null, null, null, null, null];
  async function save(filename, png) {
    if (!png.startsWith('data:image/png;base64,')) throw new Error('Invalid rendered image for ' + filename);
    await writeFile(path.join(dir, filename + '.png'), Buffer.from(png.slice(22), 'base64'));
  }
  for (const [index, layer] of layers.entries()) {
    if (layer.group === 0) await save('part-' + index, await evaluate('keshinRigTexture(' + index + ')'));
  }
  for (let group = 1; group <= 5; group++) {
    const poses = variants(group);
    for (const [index, [name]] of selected.entries()) {
      for (const [variant, [pose, voice, vowel]] of poses.entries()) {
        const { png, bounds } = await evaluate('keshinRigFeature(' + js(name) + ',' + group + ',' +
            js(pose) + ',' + voice + ',' + js(vowel ?? '') + ')');
        if (bounds) {
          const box = groupBounds[group];
          groupBounds[group] = box ? [Math.min(box[0], bounds[0]), Math.min(box[1], bounds[1]),
            Math.max(box[2], bounds[2]), Math.max(box[3], bounds[3])] : bounds;
        }
        await save('feature-' + index + '-' + group + '-' + variant, png);
      }
    }
    if (!groupBounds[group]) throw new Error('Empty feature group ' + group);
    console.log('Keshin2D feature group ' + group + ' captured');
  }
  const vertices = [];
  for (let y = -2; y <= 2; y++) for (let x = -2; x <= 2; x++) {
    vertices.push(await evaluate('keshinRigGeometry(' + x / 2 + ',' + y / 2 + ',' + js(groupBounds) + ')'));
  }
  await writeFile(path.join(dir, 'rig.json'), js({
    width: await evaluate('document.querySelector("#view").width'),
    height: await evaluate('document.querySelector("#view").height'),
    layers, overBrow, pivot, selected, groupBounds, vertices,
    counts: Array.from({ length: 5 }, (_, i) => variants(i + 1).length),
  }));
}
