// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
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
