(() => {
  "use strict";

  const STORAGE_KEY = "switch_reader_api_key";

  const state = {
    apiKey: localStorage.getItem(STORAGE_KEY) || "",
    activeTab: "library",
    selectedEpubFile: null,
    selectedConvFile: null,
    previewJobId: null,
    previewChapter: 0,
    previewChapterCount: 0,
    previewFontSize: 18,
  };

  const $ = (id) => document.getElementById(id);

  function escapeHtml(text) {
    return String(text ?? "")
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;")
      .replace(/'/g, "&#39;");
  }

  function formatBytes(bytes) {
    if (!Number.isFinite(bytes) || bytes <= 0) return "0 B";
    const units = ["B", "KB", "MB", "GB"];
    let idx = 0;
    let val = bytes;
    while (val >= 1024 && idx < units.length - 1) {
      val /= 1024;
      idx++;
    }
    return `${val.toFixed(idx === 0 ? 0 : 1)} ${units[idx]}`;
  }

  function formatDate(iso) {
    if (!iso) return "";
    const d = new Date(iso);
    if (Number.isNaN(d.getTime())) return iso;
    return d.toLocaleString("pt-BR", { dateStyle: "short", timeStyle: "short" });
  }

  let toastTimer = null;
  function showToast(message, kind = "info") {
    const el = $("toast");
    el.textContent = message;
    el.className = `toast ${kind}`;
    el.classList.remove("hidden");
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => el.classList.add("hidden"), 4000);
  }

  function openModal(id) {
    $(id).classList.remove("hidden");
  }

  function closeModal(id) {
    $(id).classList.add("hidden");
  }

  async function apiFetch(url, options = {}) {
    const headers = Object.assign({}, options.headers || {});
    if (state.apiKey) {
      headers["Authorization"] = `Bearer ${state.apiKey}`;
    }
    const resp = await fetch(url, Object.assign({}, options, { headers }));
    if (resp.status === 401) {
      $("authNotice").classList.remove("hidden");
      throw new Error("Senha incorreta ou não informada. Clique em 'Senha' no topo.");
    }
    if (!resp.ok) {
      let detail = `Erro HTTP ${resp.status}`;
      try {
        const body = await resp.json();
        if (body.detail) detail = body.detail;
      } catch (_err) {
        // ignore parse failure
      }
      throw new Error(detail);
    }
    $("authNotice").classList.add("hidden");
    return resp;
  }

  function tokenQuery() {
    return state.apiKey ? `?token=${encodeURIComponent(state.apiKey)}` : "";
  }

  // ------------------------------------------------------------------
  // Abas
  // ------------------------------------------------------------------
  function switchTab(tabName) {
    state.activeTab = tabName;
    document.querySelectorAll(".tab-btn").forEach((btn) => {
      const isActive = btn.dataset.tab === tabName;
      btn.classList.toggle("active", isActive);
      btn.setAttribute("aria-selected", String(isActive));
    });
    $("tabLibrary").classList.toggle("active", tabName === "library");
    $("tabConverter").classList.toggle("active", tabName === "converter");

    if (tabName === "library" && state.apiKey) loadBooks();
    if (tabName === "converter" && state.apiKey) loadJobs();
  }

  // ------------------------------------------------------------------
  // Drag & Drop helper
  // ------------------------------------------------------------------
  function setupDropZone(zoneEl, inputEl, allowedExts, onFile) {
    const pickFile = (file) => {
      if (!file) return;
      const lower = file.name.toLowerCase();
      if (!allowedExts.some((ext) => lower.endsWith(ext))) {
        showToast(`Formato inválido. Aceito: ${allowedExts.join(", ")}`, "error");
        return;
      }
      onFile(file);
    };

    zoneEl.addEventListener("click", () => inputEl.click());
    zoneEl.addEventListener("keydown", (e) => {
      if (e.key === "Enter" || e.key === " ") {
        e.preventDefault();
        inputEl.click();
      }
    });
    inputEl.addEventListener("change", () => pickFile(inputEl.files[0]));

    zoneEl.addEventListener("dragover", (e) => {
      e.preventDefault();
      zoneEl.classList.add("dragover");
    });
    zoneEl.addEventListener("dragleave", () => zoneEl.classList.remove("dragover"));
    zoneEl.addEventListener("drop", (e) => {
      e.preventDefault();
      zoneEl.classList.remove("dragover");
      pickFile(e.dataTransfer.files[0]);
    });
  }

  // ------------------------------------------------------------------
  // Saúde do servidor
  // ------------------------------------------------------------------
  async function checkHealth() {
    const badge = $("statusBadge");
    const lanBadge = $("lanUrlBadge");
    const switchHint = $("switchConnectHint");
    try {
      const resp = await fetch("/api/v1/health");
      if (!resp.ok) throw new Error("offline");
      const data = await resp.json();
      $("appVersion").textContent = `v${data.version}`;
      badge.textContent = "Servidor online";
      badge.className = "status-badge ok";
      if (data.lan_url) {
        lanBadge.textContent = `No Switch: ${data.lan_url}`;
        lanBadge.classList.remove("hidden");
        if (switchHint) {
          switchHint.innerHTML = `No Switch, configure URL: <code>${escapeHtml(data.lan_url)}</code> e esta mesma senha (uma única vez).`;
        }
      }
    } catch (_err) {
      badge.textContent = "Offline";
      badge.className = "status-badge err";
    }
  }

  // ------------------------------------------------------------------
  // ABA 1: Biblioteca & Upload EPUB
  // ------------------------------------------------------------------
  async function loadBooks() {
    const q = $("searchBooks").value.trim();
    const params = q ? `?q=${encodeURIComponent(q)}` : "";
    try {
      const resp = await apiFetch(`/api/v1/books${params}`);
      const data = await resp.json();
      renderBooks(data.items || []);
    } catch (err) {
      showToast(err.message, "error");
    }
  }

  function renderBooks(books) {
    const grid = $("booksGrid");
    $("booksCount").textContent = String(books.length);
    $("booksEmpty").classList.toggle("hidden", books.length > 0);

    grid.innerHTML = books
      .map((book) => {
        const coverHtml = book.has_cover
          ? `<img src="/api/v1/books/${escapeHtml(book.id)}/cover${tokenQuery()}" alt="Capa de ${escapeHtml(book.title)}" loading="lazy">`
          : `<span>Sem capa</span>`;
        const tags = (book.tags || "")
          .split(",")
          .map((t) => t.trim())
          .filter(Boolean)
          .slice(0, 4)
          .map((t) => `<span class="tag-chip">${escapeHtml(t)}</span>`)
          .join("");
        const pct = book.progress ? Math.round(book.progress.percent) : 0;
        const downloadUrl = `/api/v1/books/${encodeURIComponent(book.id)}/download${tokenQuery()}`;
        const exportUrl = `/api/v1/admin/books/${encodeURIComponent(book.id)}/highlights/export${tokenQuery()}`;

        return `
          <article class="book-card">
            <div class="book-top">
              <div class="cover-box">${coverHtml}</div>
              <div class="book-info">
                <h3 class="book-title" title="${escapeHtml(book.title)}">${escapeHtml(book.title)}</h3>
                <p class="book-author">${escapeHtml(book.author)}</p>
                ${tags ? `<div class="book-tags">${tags}</div>` : ""}
                <div class="book-meta">
                  ${book.chapter_count} cap. · ${formatBytes(book.file_size)} · ${book.highlight_count} grifo(s)
                </div>
              </div>
            </div>
            <div class="book-progress" title="Progresso: ${pct}%">
              <div class="book-progress-fill" style="width: ${pct}%"></div>
            </div>
            <div class="book-actions">
              <button class="btn btn-ghost btn-sm" type="button" data-action="edit" data-book='${escapeHtml(JSON.stringify({
                id: book.id,
                title: book.title,
                author: book.author,
                tags: book.tags,
                description: book.description,
              }))}'>Editar</button>
              <a class="btn btn-ghost btn-sm" href="${downloadUrl}" download>Baixar</a>
              <a class="btn btn-ghost btn-sm" href="${exportUrl}" download>Grifos .md</a>
              <button class="btn btn-danger btn-sm" type="button" data-action="delete" data-id="${escapeHtml(book.id)}" data-title="${escapeHtml(book.title)}">Excluir</button>
            </div>
          </article>
        `;
      })
      .join("");
  }

  function uploadEpubForm(e) {
    e.preventDefault();
    if (!state.apiKey) {
      openModal("apiKeyModal");
      return;
    }
    if (!state.selectedEpubFile) {
      showToast("Selecione um arquivo .epub primeiro.", "error");
      return;
    }

    const formData = new FormData();
    formData.append("file", state.selectedEpubFile);
    const title = $("epubTitle").value.trim();
    const author = $("epubAuthor").value.trim();
    const tags = $("epubTags").value.trim();
    if (title) formData.append("title", title);
    if (author) formData.append("author", author);
    if (tags) formData.append("tags", tags);

    const btn = $("btnUploadEpub");
    const wrap = $("epubProgressWrap");
    const bar = $("epubProgressBar");
    const txt = $("epubProgressText");
    btn.disabled = true;
    wrap.classList.remove("hidden");
    bar.style.setProperty("--pct", "0%");
    txt.textContent = "0%";

    const xhr = new XMLHttpRequest();
    xhr.open("POST", "/api/v1/admin/books");
    xhr.setRequestHeader("Authorization", `Bearer ${state.apiKey}`);

    xhr.upload.addEventListener("progress", (ev) => {
      if (ev.lengthComputable) {
        const pct = Math.round((ev.loaded / ev.total) * 100);
        bar.style.setProperty("--pct", `${pct}%`);
        txt.textContent = `${pct}%`;
      }
    });

    xhr.addEventListener("load", () => {
      btn.disabled = false;
      wrap.classList.add("hidden");
      if (xhr.status >= 200 && xhr.status < 300) {
        showToast("EPUB enviado para a biblioteca!", "success");
        state.selectedEpubFile = null;
        $("epubUploadForm").reset();
        $("epubSelectedFile").textContent = "";
        loadBooks();
      } else {
        let msg = `Erro HTTP ${xhr.status}`;
        try {
          msg = JSON.parse(xhr.responseText).detail || msg;
        } catch (_err) {
          // ignore
        }
        if (xhr.status === 401) $("authNotice").classList.remove("hidden");
        showToast(msg, "error");
      }
    });

    xhr.addEventListener("error", () => {
      btn.disabled = false;
      wrap.classList.add("hidden");
      showToast("Falha de rede ao enviar o arquivo.", "error");
    });

    xhr.send(formData);
  }

  // ------------------------------------------------------------------
  // ABA 2: Conversor PDF / MOBI -> EPUB
  // ------------------------------------------------------------------
  async function loadJobs() {
    try {
      const resp = await apiFetch("/api/v1/admin/converter/jobs");
      const data = await resp.json();
      renderJobs(data.items || []);
    } catch (err) {
      showToast(err.message, "error");
    }
  }

  function renderJobs(jobs) {
    const list = $("jobsList");
    $("jobsCount").textContent = String(jobs.length);
    $("jobsEmpty").classList.toggle("hidden", jobs.length > 0);

    list.innerHTML = jobs
      .map((job) => {
        const coverHtml = job.has_cover
          ? `<img src="/api/v1/admin/converter/${escapeHtml(job.id)}/cover${tokenQuery()}" alt="Capa de ${escapeHtml(job.title)}" loading="lazy">`
          : `<span>${escapeHtml(job.source_format.toUpperCase())}</span>`;
        const dlUrl = `/api/v1/admin/converter/${encodeURIComponent(job.id)}/download${tokenQuery()}`;
        const warningsHtml =
          job.warnings && job.warnings.length
            ? `<ul class="job-warnings">${job.warnings.map((w) => `<li>${escapeHtml(w)}</li>`).join("")}</ul>`
            : "";

        return `
          <article class="job-card">
            <div class="cover-box">${coverHtml}</div>
            <div class="job-info">
              <h3 class="job-title">${escapeHtml(job.title)}</h3>
              <p class="job-meta">
                ${escapeHtml(job.author)} · origem: <strong>${escapeHtml(job.source_format.toUpperCase())}</strong>
                (${escapeHtml(job.original_name)}) · ${job.chapter_count} cap. · ${formatBytes(job.file_size)}
                · expira em ${formatDate(job.expires_at)}
              </p>
              ${warningsHtml}
            </div>
            <div class="job-actions">
              <button class="btn btn-ghost btn-sm" type="button" data-action="preview" data-id="${escapeHtml(job.id)}">Pré-visualizar</button>
              <a class="btn btn-primary btn-sm" href="${dlUrl}" download>Baixar EPUB</a>
              <button class="btn btn-danger btn-sm" type="button" data-action="delete-job" data-id="${escapeHtml(job.id)}">Descartar</button>
            </div>
          </article>
        `;
      })
      .join("");
  }

  async function submitConverterForm(e) {
    e.preventDefault();
    if (!state.apiKey) {
      openModal("apiKeyModal");
      return;
    }
    if (!state.selectedConvFile) {
      showToast("Selecione um arquivo .pdf, .mobi ou .azw3.", "error");
      return;
    }

    const formData = new FormData();
    formData.append("file", state.selectedConvFile);
    const title = $("convTitle").value.trim();
    const author = $("convAuthor").value.trim();
    if (title) formData.append("title", title);
    if (author) formData.append("author", author);
    formData.append("detect_chapters", String($("optDetectChapters").checked));
    formData.append("strip_headers_footers", String($("optStripHeaders").checked));
    formData.append("include_cover", String($("optIncludeCover").checked));

    const btn = $("btnConvert");
    const statusMsg = $("convStatusMsg");
    btn.disabled = true;
    statusMsg.textContent = "Convertendo arquivo para EPUB... aguarde.";
    statusMsg.classList.remove("hidden");

    try {
      const resp = await apiFetch("/api/v1/admin/converter/convert", {
        method: "POST",
        body: formData,
      });
      const job = await resp.json();
      if (job.warnings?.length) {
        showToast(`EPUB gerado com avisos. Consulte a conversão de ${job.title}.`);
      } else {
        showToast(`Conversão concluída: ${job.title}`, "success");
      }
      state.selectedConvFile = null;
      $("converterForm").reset();
      $("optDetectChapters").checked = true;
      $("optStripHeaders").checked = true;
      $("optIncludeCover").checked = true;
      $("convSelectedFile").textContent = "";
      await loadJobs();
      openPreview(job.id, 0);
    } catch (err) {
      showToast(err.message, "error");
    } finally {
      btn.disabled = false;
      statusMsg.classList.add("hidden");
    }
  }

  // ------------------------------------------------------------------
  // Pré-visualizador estilo Switch OLED
  // ------------------------------------------------------------------
  async function openPreview(jobId, chapterIdx = 0) {
    try {
      const resp = await apiFetch(
        `/api/v1/admin/converter/${encodeURIComponent(jobId)}/preview?chapter=${chapterIdx}`
      );
      const data = await resp.json();
      state.previewJobId = jobId;
      state.previewChapter = data.current_index;
      state.previewChapterCount = (data.chapters || []).length;

      $("previewTitle").textContent = data.title || "Pré-visualização";
      $("previewAuthor").textContent = `${data.author || "Desconhecido"} · ${data.word_count || 0} palavras neste capítulo`;
      $("previewDownloadBtn").href = `/api/v1/admin/converter/${encodeURIComponent(jobId)}/download${tokenQuery()}`;

      const tocList = $("previewTocList");
      tocList.innerHTML = (data.chapters || [])
        .map(
          (ch) => `
            <li>
              <button
                type="button"
                data-chap="${ch.index}"
                class="${ch.index === data.current_index ? "active" : ""}"
              >${escapeHtml(ch.title)}</button>
            </li>
          `
        )
        .join("");

      const contentEl = $("previewContent");
      contentEl.innerHTML = data.html || "<p><em>Capítulo vazio.</em></p>";
      contentEl.style.fontSize = `${state.previewFontSize}px`;
      contentEl.scrollTop = 0;

      $("previewChapStatus").textContent =
        state.previewChapterCount > 0
          ? `Capítulo ${state.previewChapter + 1} de ${state.previewChapterCount}`
          : "Sem capítulos";
      $("btnPrevChap").disabled = state.previewChapter <= 0;
      $("btnNextChap").disabled = state.previewChapter >= state.previewChapterCount - 1;

      openModal("previewModal");
    } catch (err) {
      showToast(err.message, "error");
    }
  }

  // ------------------------------------------------------------------
  // Inicialização e eventos
  // ------------------------------------------------------------------
  function init() {
    // Abas
    document.querySelectorAll(".tab-btn").forEach((btn) => {
      btn.addEventListener("click", () => switchTab(btn.dataset.tab));
    });

    // Modais close
    document.querySelectorAll("[data-close]").forEach((el) => {
      el.addEventListener("click", () => closeModal(el.dataset.close));
    });

    // API Key modal
    const openKeyModal = () => {
      $("apiKeyInput").value = state.apiKey;
      openModal("apiKeyModal");
    };
    $("btnApiKey").addEventListener("click", openKeyModal);
    $("btnAuthNoticeOpen").addEventListener("click", openKeyModal);
    $("btnSaveApiKey").addEventListener("click", () => {
      state.apiKey = $("apiKeyInput").value.trim();
      localStorage.setItem(STORAGE_KEY, state.apiKey);
      closeModal("apiKeyModal");
      if (state.apiKey) {
        loadBooks();
        loadJobs();
      } else {
        $("authNotice").classList.remove("hidden");
      }
    });

    // Drop zones
    setupDropZone($("epubDropZone"), $("epubFileInput"), [".epub"], (file) => {
      state.selectedEpubFile = file;
      $("epubSelectedFile").textContent = `${file.name} (${formatBytes(file.size)})`;
    });
    setupDropZone($("convDropZone"), $("convFileInput"), [".pdf", ".mobi", ".azw3"], (file) => {
      state.selectedConvFile = file;
      $("convSelectedFile").textContent = `${file.name} (${formatBytes(file.size)})`;
    });

    // Forms
    $("epubUploadForm").addEventListener("submit", uploadEpubForm);
    $("converterForm").addEventListener("submit", submitConverterForm);

    // Search & refresh
    let searchTimer = null;
    $("searchBooks").addEventListener("input", () => {
      clearTimeout(searchTimer);
      searchTimer = setTimeout(loadBooks, 250);
    });
    $("btnRefreshBooks").addEventListener("click", loadBooks);
    $("btnRefreshJobs").addEventListener("click", loadJobs);

    // Books actions delegation
    $("booksGrid").addEventListener("click", async (e) => {
      const btn = e.target.closest("button[data-action]");
      if (!btn) return;
      const action = btn.dataset.action;
      if (action === "edit") {
        const info = JSON.parse(btn.dataset.book);
        $("editBookId").value = info.id;
        $("editBookTitle").value = info.title || "";
        $("editBookAuthor").value = info.author || "";
        $("editBookTags").value = info.tags || "";
        $("editBookDescription").value = info.description || "";
        openModal("editBookModal");
      } else if (action === "delete") {
        if (!confirm(`Excluir "${btn.dataset.title}" da biblioteca?`)) return;
        try {
          await apiFetch(`/api/v1/admin/books/${encodeURIComponent(btn.dataset.id)}`, {
            method: "DELETE",
          });
          showToast("Livro removido.", "success");
          loadBooks();
        } catch (err) {
          showToast(err.message, "error");
        }
      }
    });

    // Edit book save
    $("editBookForm").addEventListener("submit", async (e) => {
      e.preventDefault();
      const id = $("editBookId").value;
      try {
        await apiFetch(`/api/v1/admin/books/${encodeURIComponent(id)}`, {
          method: "PATCH",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify({
            title: $("editBookTitle").value.trim(),
            author: $("editBookAuthor").value.trim(),
            tags: $("editBookTags").value.trim(),
            description: $("editBookDescription").value.trim(),
          }),
        });
        closeModal("editBookModal");
        showToast("Metadados atualizados!", "success");
        loadBooks();
      } catch (err) {
        showToast(err.message, "error");
      }
    });

    // Jobs actions delegation
    $("jobsList").addEventListener("click", async (e) => {
      const btn = e.target.closest("button[data-action]");
      if (!btn) return;
      const action = btn.dataset.action;
      if (action === "preview") {
        openPreview(btn.dataset.id, 0);
      } else if (action === "delete-job") {
        try {
          await apiFetch(`/api/v1/admin/converter/${encodeURIComponent(btn.dataset.id)}`, {
            method: "DELETE",
          });
          showToast("Conversão descartada.", "success");
          loadJobs();
        } catch (err) {
          showToast(err.message, "error");
        }
      }
    });

    // Preview reader controls
    $("previewTocList").addEventListener("click", (e) => {
      const btn = e.target.closest("button[data-chap]");
      if (!btn || !state.previewJobId) return;
      openPreview(state.previewJobId, Number(btn.dataset.chap));
    });
    $("btnPrevChap").addEventListener("click", () => {
      if (state.previewJobId && state.previewChapter > 0) {
        openPreview(state.previewJobId, state.previewChapter - 1);
      }
    });
    $("btnNextChap").addEventListener("click", () => {
      if (state.previewJobId && state.previewChapter < state.previewChapterCount - 1) {
        openPreview(state.previewJobId, state.previewChapter + 1);
      }
    });
    $("btnFontDec").addEventListener("click", () => {
      state.previewFontSize = Math.max(13, state.previewFontSize - 2);
      $("previewContent").style.fontSize = `${state.previewFontSize}px`;
      $("fontSizeLabel").textContent = `${state.previewFontSize}px`;
    });
    $("btnFontInc").addEventListener("click", () => {
      state.previewFontSize = Math.min(34, state.previewFontSize + 2);
      $("previewContent").style.fontSize = `${state.previewFontSize}px`;
      $("fontSizeLabel").textContent = `${state.previewFontSize}px`;
    });
    document.querySelectorAll(".theme-pill").forEach((pill) => {
      pill.addEventListener("click", () => {
        document.querySelectorAll(".theme-pill").forEach((p) => p.classList.remove("active"));
        pill.classList.add("active");
        $("readerShell").dataset.theme = pill.dataset.theme;
      });
    });

    checkHealth();
    if (state.apiKey) {
      loadBooks();
    } else {
      $("authNotice").classList.remove("hidden");
    }
  }

  document.addEventListener("DOMContentLoaded", init);
})();
