// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
function makeRenderer(data) {
  const [units, tex, palette, turns] = data;
  for (const v of Object.values(tex)) v[2] = Uint8Array.from(atob(v[2]), ch => ch.charCodeAt(0));
  const rad = Math.PI / 180;
  function rotate(p, k, a) {
    const i = (k + 1) % 3,
      j = (k + 2) % 3,
      c = Math.cos(a * rad),
      s = Math.sin(a * rad),
      u = p[i],
      v = p[j];
    p[i] = c * u - s * v;
    p[j] = s * u + c * v;
    return p;
  }
  function draw(id, N, angle, elev, open, time, zoom = 1) {
    const parts = units[id][1],
      scene = [],
      pixels = new Uint8ClampedArray(N * N * 4),
      depth = new Float32Array(N * N).fill(-Infinity);
    let minX = Infinity,
      minY = Infinity,
      maxX = -Infinity,
      maxY = -Infinity;
    for (let t = 0; t < parts.length; t++) {
      const [label, parent, origin, pts, faces] = parts[t];
      const vertices = pts.map(pt => {
        let v = pt.slice();
        for (let k = t; k >= 0; k = parts[k][1]) {
          let [piece,, offset] = parts[k];
          if (id === 'armsolar' && turns[piece]) rotate(v, turns[piece][0], turns[piece][1] * open);
          if (id === 'armwin' && piece === 'blades') rotate(v, 2, time * 90);
          if (id === 'armmex' && piece === 'arms') rotate(v, 1, time * 28);
          for (let j = 0; j < 3; j++) v[j] += offset[j];
        }
        rotate(v, 1, angle);
        rotate(v, 0, elev);
        return [v[0], -v[1], v[2]];
      });
      for (const [mat, ...indices] of faces) {
        for (const i of indices) {
          const [x, y] = vertices[i];
          minX = Math.min(minX, x);
          maxX = Math.max(maxX, x);
          minY = Math.min(minY, y);
          maxY = Math.max(maxY, y);
        }
        scene.push([mat, indices.map(i => vertices[i].slice())]);
      }
    }
    // Fixed bounds keep the camera still during deployment.
    if (id === "armsolar") {
      minX = -2850000;
      maxX = 2850000;
      minY = -2820000;
      maxY = 2470000;
    }
    const scale = N * .87 * zoom / Math.max(maxX - minX, maxY - minY, 1);
    for (const [mat, vs] of scene) {
      const texture = tex[mat],
        uv = [[0, 0], [1, 0], [1, 1], [0, 1]];
      // Inset UVs at the narrow end so both triangles share a planar grid.
      if (mat === "corsol1a" && vs.length === 4) {
        const lens = vs.map((v, i) => Math.hypot(...v.map((a, k) => a - vs[(i + 1) % 4][k])));
        const short = lens.indexOf(Math.min(...lens)),
          f = (1 - lens[short] / lens[(short + 2) % 4]) / 2;
        for (let j = 0; j < 4; j++) uv[(short + j) % 4] = [[f, 0], [1 - f, 0], [1, 1], [0, 1]][j];
      }
      for (let j = 0; j < vs.length; j++) {
        let v = vs[j];
        v[0] = N / 2 + (v[0] - (minX + maxX) / 2) * scale;
        v[1] = N / 2 + (v[1] - (minY + maxY) / 2) * scale;
        v[2] *= scale;
        v.push(...(vs.length <= 4 ? uv[j] : [.5 + .5 * Math.cos(6.283 * j / vs.length), .5 + .5 * Math.sin(6.283 * j / vs.length)]));
      }
      for (let j = 1; j + 1 < vs.length; j++) {
        const a = vs[0],
          b = vs[j],
          c = vs[j + 1],
          bx = b[0] - a[0],
          by = b[1] - a[1],
          bz = b[2] - a[2],
          cx = c[0] - a[0],
          cy = c[1] - a[1],
          cz = c[2] - a[2],
          det = bx * cy - by * cx;
        if (Math.abs(det) < 1e-6) continue;
        let nx = by * cz - bz * cy,
          ny = bz * cx - bx * cz;
        const light = .67 + .65 * Math.max(0, Math.sign(det) * (-.45 * nx - .72 * ny + .52 * det) / Math.hypot(nx, ny, det));
        const l = Math.max(0, Math.floor(Math.min(a[0], b[0], c[0]))),
          r = Math.min(N, Math.ceil(Math.max(a[0], b[0], c[0]))),
          top = Math.max(0, Math.floor(Math.min(a[1], b[1], c[1]))),
          end = Math.min(N, Math.ceil(Math.max(a[1], b[1], c[1])));
        for (let y = top; y < end; y++) for (let x = l; x < r; x++) {
          const dx = x + .5 - a[0],
            dy = y + .5 - a[1],
            u = (dx * cy - dy * cx) / det,
            v = (dy * bx - dx * by) / det,
            w = 1 - u - v;
          if (Math.min(u, v, w) < -1e-7) continue;
          let z = a[2] + u * bz + v * cz,
            k = y * N + x;
          if (z <= depth[k]) continue;
          let color = mat;
          if (texture) {
            let [width, height, px] = texture;
            let s = Math.min(width - 1, Math.max(0, Math.floor((a[3] * w + b[3] * u + c[3] * v) * width))),
              q = Math.min(height - 1, Math.max(0, Math.floor((a[4] * w + b[4] * u + c[4] * v) * height)));
            color = px[q * width + s];
          }
          const rgb = palette[color] || [140, 140, 140];
          depth[k] = z;
          for (let i = 0; i < 3; i++) pixels[4 * k + i] = rgb[i] * light;
          pixels[4 * k + 3] = 255;
        }
      }
    }
    return pixels;
  }
  return draw;
}
if (typeof module !== "undefined") module.exports = makeRenderer;
