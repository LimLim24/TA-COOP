// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
const SignalFilm = (() => {
  const duration = 36,
    names = ["c349", "2b45", "de45", "7d6e"],
    tau = Math.PI * 2;
  function load() {
    return Promise.all(
      names.map(async (name) => {
        const img = new Image();
        img.src = "/" + name + ".webp";
        await img.decode();
        return img;
      }),
    );
  }
  const unit = (x) => Math.max(0, Math.min(1, x));
  const rand = (i) => (1 + ((Math.sin(i * 978.76) * 14328) % 1)) % 1;
  function paint(canvas, images, time) {
    const c = canvas.getContext("2d"),
      t = time % 8,
      scene = Math.min(3, Math.floor(time / 8));
    c.setTransform(canvas.width / 1672, 0, 0, canvas.height / 940, 0, 0);
    c.fillStyle = "#000";
    c.fillRect(0, 0, 1672, 940);
    function glow(x, y, r, rgb, a) {
      const g = c.createRadialGradient(x, y, 0, x, y, r);
      for (const [p, v] of [
        [0, 1],
        [0.12, 0.63],
        [0.38, 0.15],
        [1, 0],
      ])
        g.addColorStop(p, "rgba(" + rgb + "," + unit(v * a) + ")");
      c.fillStyle = g;
      c.fillRect(x - r, y - r, 2 * r, 2 * r);
    }
    function line(x, y, u, v, w, color) {
      c.beginPath();
      c.moveTo(x, y);
      c.lineTo(u, v);
      c.strokeStyle = color;
      c.lineWidth = w;
      c.stroke();
    }
    // Project a formation from the far valley through the camera plane.
    function fly(start, lane, height, dir) {
      const dt = t - start,
        z = 18 - 4.2 * dt;
      if (dt < 0 || z < 0.15) return;
      const roll = dir * (0.36 + 0.25 * Math.sin(dt)),
        sn = Math.sin(roll),
        cs = Math.cos(roll);
      function project([x, y, d]) {
        const k = 900 / (z + d);
        return [
          dir > 0
            ? 470 + k * (lane + x * cs - y * sn)
            : 1170 + k * (-lane + x * cs - y * sn),
          height + k * (x * sn + y * cs - 0.3),
        ];
      }
      const nose = [0, 0, -0.39],
        spine = [0, -0.09, 0.1],
        base = [0, 0.06, 0.23];
      function face(color, ...vs) {
        c.fillStyle = color;
        c.beginPath();
        for (const v of vs) c.lineTo(...project(v));
        c.closePath();
        c.fill();
      }
      const [x, y] = project(base),
        [u, v] = project([0, 0.05, 1.8]);
      c.globalAlpha = unit(dt * 1.5);
      line(x, y, u, v, 23 / z, "#effaff52");
      glow(x, y, 70 / z, "255,164,80", 1);
      for (const s of [-1, 1]) {
        const tip = [s * 0.43, 0.01, 0.23],
          edge = [s * 0.11, 0.025, 0.2];
        face("#202735", nose, tip, base);
        face(s > 0 ? "#5f6068" : "#aaa7a2", nose, spine, tip);
        face("#111724", nose, edge, base);
        face("#41434b", nose, spine, edge);
        face("#212435", edge, [s * 0.082, -0.19, 0.26], spine);
      }
      c.globalAlpha = 1;
    }
    if (time < 32) {
      c.save();
      const zoom = [
        1.17 - 0.02 * t,
        1.015 + 0.027 * t,
        1.19 - 0.021 * t,
        1.02 + 0.037 * t,
      ][scene];
      const [fx, fy] = [
        [1100, 480],
        [820, 275],
        [580, 635],
        [1150, 260],
      ][scene];
      const kick =
        scene === 2 ? Math.sin(t * 67) * 3 * Math.exp(-5 * (t % 1)) : 0;
      c.translate(fx + kick, fy - kick);
      c.scale(zoom, zoom);
      c.translate(-fx, -fy);
      c.drawImage(images[scene], 0, 0, 1672, 941);
      if (scene === 0 || scene === 1)
        for (let i = 0; i < 3; i++)
          fly(
            0.1 + i * 0.67,
            1.12 - i * 0.23,
            scene ? 185 + i * 42 : 305 + i * 15,
            scene ? -1 : 1,
          );
      c.globalCompositeOperation = "lighter";
      if (scene === 0) {
        for (let i = 0; i < 3; i++) {
          const p = (t / 2 + i / 3) % 1;
          c.beginPath();
          c.ellipse(
            1318,
            193,
            940 * p,
            185 * p,
            -0.13,
            Math.PI,
            1.96 * Math.PI,
          );
          c.strokeStyle = "rgba(125,232,213," + 0.28 * (1 - p) + ")";
          c.lineWidth = 2;
          c.stroke();
        }
        glow(1318, 193, 90, "114,240,235", Math.exp(-4 * (t % 2)));
        for (let i = 0; i < 170; i++) {
          const z = rand(i + 2);
          glow(
            (rand(i) * 1700 + 24 * z * t) % 1700,
            600 + 350 * rand(i + 11) + 17 * Math.sin(i + t),
            2 + z * 6,
            "248,244,156",
            z * (0.45 + 0.35 * Math.sin(i * 4 + t * 2)),
          );
        }
      } else if (scene === 1) {
        const power = 0.36 + 0.21 * Math.sin(t * 4) + unit((t - 4) / 3);
        glow(835, 215, 460, "163,185,255", power);
        for (let i = 0; i < 55; i++) {
          const a = i * 2.4 + t * 0.044,
            r = 180 + rand(i) * 810;
          line(
            835,
            215,
            835 + Math.cos(a) * r,
            215 + Math.sin(a) * r,
            1 + rand(i) * 9,
            "rgba(164,201,255," + 0.05 * power + ")",
          );
        }
        for (let i = 0; i < 260; i++) {
          const p = (rand(i) + t * 0.27) % 1;
          glow(
            835 + Math.cos(i * 38 + p * 3) * p * 270,
            215 - p * 240,
            3 + rand(i) * 6,
            "162,214,255",
            Math.sin(p * Math.PI),
          );
        }
        glow(835, 215, 2200, "255,255,255", unit((t - 6.6) * 1.7));
      } else if (scene === 2) {
        for (const [x, y] of [
          [99, 135],
          [559, 399],
          [730, 389],
          [1206, 370],
          [1616, 440],
        ]) {
          glow(
            x,
            y,
            180,
            "255,134,37",
            0.36 + 0.14 * Math.sin(17 * t + x) + 0.17 * Math.sin(26 * t + y),
          );
          for (let i = 0; i < 64; i++) {
            const p = (rand(i) + t * (0.23 + 0.27 * rand(i + 4))) % 1;
            glow(
              x + 36 * Math.sin(i + p * 5) + p * 115,
              y - p * 248,
              2 + 7 * rand(i + 9),
              "255,153,55",
              1 - p,
            );
          }
        }
        for (let i = 0; i < 17; i++) {
          const p = (t - i * 0.45) / 0.32;
          if (p < 0 || p > 1) continue;
          const x = i % 2 ? 1920 * p - 170 : 1850 - 1920 * p,
            y = 390 + rand(i) * 280;
          line(x, y, x + (i % 2 ? -320 : 320), y - 23, 3, "#ffb975");
          glow(x, y, 54, "255,138,54", 1);
        }
        for (const at of [1.1, 2.45, 4.4, 5.8, 7.1]) {
          const p = t - at;
          if (p >= 0) {
            glow(1174, 468, 520, "255,155,58", 2 * Math.exp(-11 * p));
            glow(1174, 468, 158, "255,235,166", 3 * Math.exp(-12 * p));
          }
        }
      } else {
        for (let i = 0; i < 1250; i++) {
          const speed = 350 + rand(i + 5) * 990,
            x =
              ((rand(i) * 2000 + 1900 - ((t * 0.33 * speed) % 2000)) % 2000) -
              140,
            y = (rand(i + 3) * 1000 + t * speed) % 1000;
          line(x, y, x - 9, y + 27, 0.9, "#aacedc32");
        }
        for (let i = 0; i < 600; i++) {
          const p = (rand(i) + t * (0.55 + rand(i + 7))) % 1,
            x = rand(i + 1) * 1690;
          glow(
            x + 65 * p,
            662 - 400 * rand(i + 2) * p * (1 - p),
            2 + 6 * rand(i + 6),
            "181,213,222",
            0.52 * (1 - p),
          );
        }
        const charge = unit((t - 2) / 4.55);
        glow(1384, 147, 390, "62,255,90", 0.19 + charge * 0.88);
        for (let i = 0; i < 230; i++) {
          const p = 1 - ((rand(i) + t * 0.51) % 1),
            a = i + 2 * p;
          glow(
            1384 + Math.cos(a) * p * 356,
            147 + Math.sin(a) * p * 356,
            9,
            "111,255,98",
            charge * (1 - p),
          );
        }
        glow(1384, 147, 5600, "185,255,197", unit((t - 6.37) * 3.6));
      }
      c.restore();
      c.fillStyle =
        "rgba(0,0,0," +
        (scene === 1 || scene === 3
          ? unit((t - 7.3) / 0.7)
          : unit(Math.max((t - 7.35) / 0.65, 1 - t / 0.7))) +
        ")";
      c.fillRect(0, 0, 1672, 940);
    } else {
      c.save();
      c.translate(836, 470);
      const p = time - 32;
      c.globalAlpha = unit(Math.min(p * 6, (4 - p) * 1.6));
      glow(0, 32, 680, "111,56,9", 0.46);
      c.textAlign = "center";
      const g = c.createLinearGradient(0, -125, 0, 95);
      ["#a46a23", "#ffedac", "#edb34c", "#fff0b4", "#aa6824"].forEach((k, i) =>
        g.addColorStop(i / 4, k),
      );
      c.fillStyle = g;
      c.font = "bold 55px sans-serif";
      c.fillText("T   O   T   A   L", 0, -78);
      c.scale(1 + p * 0.012, 1.4 + p * 0.016);
      c.font = "900 136px sans-serif";
      c.fillText("ANNIHILATION", 0, 66);
      c.restore();
    }
  }
  return { load, paint, duration };
})();

TaMenu.provide("cinema", () => {
  if (document.getElementById("cinema")) return;
  const dialog = document.createElement("dialog"),
    canvas = document.createElement("canvas"),
    skip = document.createElement("button"),
    status = document.createElement("output");
  dialog.id = "cinema";
  dialog.setAttribute("aria-label", "Signal • Opening cinematic");
  canvas.width = 1672;
  canvas.height = 940;
  status.textContent = "Loading film…";
  skip.textContent = "Skip";
  dialog.append(canvas, status, skip);
  document.body.append(dialog);
  dialog.showModal();
  const score = new Audio("/signal.mp3");
  score.volume = window.TaMusic?.volume ?? 0.5;
  score.muted = window.TaMusic?.muted || !!window.TaMusic?.status().playing;
  let frame;
  function close() {
    clearTimeout(timeout);
    cancelAnimationFrame(frame);
    score.pause();
    score.removeAttribute("src");
    score.load();
    dialog.close();
    dialog.remove();
  }
  skip.onclick = close;
  dialog.oncancel = (event) => {
    event.preventDefault();
    close();
  };
  dialog.onkeydown = (event) => event.stopPropagation();
  const timeout = setTimeout(() => {
    if (dialog.open && status.textContent === "Loading film…")
      status.textContent = "Still loading. You can skip and try again.";
  }, 8000);
  SignalFilm.load()
    .then((images) => {
      if (!dialog.open) return;
      clearTimeout(timeout);
      status.textContent = "";
      score.play().catch(() => {});
      const start = performance.now();
      function tick(now) {
        if (!dialog.open) return;
        const elapsed = (now - start) / 1000;
        // Keep the film moving if a browser blocks audio or the stream stalls.
        const time = Math.max(elapsed, score.currentTime);
        if (score.ended || time >= SignalFilm.duration) return close();
        SignalFilm.paint(canvas, images, time);
        frame = requestAnimationFrame(tick);
      }
      tick(start);
    })
    .catch(() => {
      clearTimeout(timeout);
      status.textContent =
        "Film unavailable. Check the room connection and try again.";
      skip.textContent = "Back";
    });
});

// Keep a player's longer cut on their device. The room receives no file data.
TaMenu.provide("movie", () => {
  const picker = document.createElement("input");
  picker.type = "file";
  picker.accept = "video/mp4,video/webm";
  picker.onchange = () => {
    const file = picker.files[0];
    if (!file || document.getElementById("cinema")) return;
    const dialog = document.createElement("dialog");
    const movie = document.createElement("video");
    const back = document.createElement("button");
    const message = document.createElement("output");
    const url = URL.createObjectURL(file);
    dialog.id = "cinema";
    dialog.setAttribute("aria-label", "Local film");
    back.textContent = "Back";
    back.className = "movie-back";
    movie.controls = true;
    movie.playsInline = true;
    movie.volume = window.TaMusic?.volume ?? 0.5;
    movie.muted = window.TaMusic?.muted || !!window.TaMusic?.status().playing;
    movie.onerror = () => {
      message.textContent = "Cannot play this video. Try another MP4 or WebM.";
    };
    dialog.onclose = () => {
      movie.onerror = null;
      movie.pause();
      movie.removeAttribute("src");
      movie.load();
      URL.revokeObjectURL(url);
      dialog.remove();
    };
    movie.onended = back.onclick = () => dialog.close();
    dialog.onkeydown = (event) => event.stopPropagation();
    dialog.append(movie, message, back);
    document.body.append(dialog);
    dialog.showModal();
    movie.src = url;
    movie.play().catch(() => {
      // The native controls remain available when autoplay is blocked.
    });
  };
  picker.click();
});
