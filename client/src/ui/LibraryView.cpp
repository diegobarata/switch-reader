#include "LibraryView.hpp"

#include "../core/ApiClient.hpp"
#include "../epub/EpubDocument.hpp"
#include "../platform/IPlatform.hpp"
#include "../render/Renderer.hpp"
#include "../render/Theme.hpp"

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cstdio>
#ifdef _WIN32
#include <filesystem>
#include <io.h>
namespace fs = std::filesystem;
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace sr {

namespace {
std::string formatSize(uint64_t bytes) {
    char buf[32];
    if (bytes >= 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.0f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    }
    return buf;
}
} // namespace

LibraryView::LibraryView(IPlatform& platform, Database& db, ApiClient& api, AppConfig& config)
    : platform_(platform), db_(db), api_(api), config_(config) {}

void LibraryView::scanLocalBooks() {
    auto registerFile = [this](const std::string& fullPath, const std::string& fileName, uint64_t fileSize) {
        size_t dot = fileName.find_last_of('.');
        if (dot == std::string::npos) return;
        std::string ext = fileName.substr(dot);
        for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".epub") return;

        std::string stem = fileName.substr(0, dot);
        BookRecord existing;
        const bool known = db_.getBook(stem, existing);
        if (known && existing.isDownloaded) {
            return;
        }
        if (known && !existing.isLocalOnly) {
            db_.markBookDownloaded(stem, fullPath, fileSize);
            return;
        }
        // Only register as local-only if filename isn't a known server book UUID
        EpubDocument doc;
        BookRecord rec;
        rec.id = stem;
        rec.localPath = fullPath;
        rec.fileSize = fileSize;
        rec.isDownloaded = true;
        rec.isLocalOnly = true;
        if (doc.open(rec.localPath)) {
            rec.title = doc.title();
            rec.author = doc.author();
            rec.chapterCount = doc.chapterCount();
            doc.close();
        } else {
            rec.title = stem;
            rec.author = "Arquivo local";
        }
        db_.upsertLocalOnlyBook(rec);
    };

#ifdef _WIN32
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(platform_.booksDir(), ec)) {
        if (!entry.is_regular_file(ec)) continue;
        registerFile(entry.path().string(), entry.path().filename().string(), entry.file_size(ec));
    }
#else
    std::string dirPath = platform_.booksDir();
    DIR* dir = opendir(dirPath.c_str());
    if (!dir) return;
    if (!dirPath.empty() && dirPath.back() != '/') dirPath.push_back('/');
    struct dirent* ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        std::string full = dirPath + name;
        struct stat st {};
        if (stat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        registerFile(full, name, static_cast<uint64_t>(st.st_size));
    }
    closedir(dir);
#endif
}

void LibraryView::refresh() {
    books_ = db_.listBooks(!showRemoteTab_);
    if (showRemoteTab_) {
        std::erase_if(books_, [](const BookRecord& book) { return book.isLocalOnly && !book.isDownloaded; });
    }
    if (books_.empty()) selectedIdx_ = 0;
    else selectedIdx_ = std::clamp(selectedIdx_, 0, static_cast<int>(books_.size()) - 1);
}

void LibraryView::triggerPrimaryAction(const BookRecord& b) {
    if (!bookToRemove_.empty() || pendingDownloads_.contains(b.id)) return;
    bool fileExists = false;
    if (b.isDownloaded && !b.localPath.empty()) {
        FILE* f = std::fopen(b.localPath.c_str(), "rb");
        if (f) {
            fileExists = true;
            std::fclose(f);
        }
    }
    if (fileExists) {
        if (onOpenBook_) onOpenBook_(b);
    } else if (!b.isLocalOnly) {
        std::string dest = platform_.booksDir() + b.id + ".epub";
        pendingDownloads_.insert(b.id);
        api_.enqueueDownloadBook(b.id, dest);
        statusMsg_ = "Baixando: " + b.title + "...";
    }
}

void LibraryView::requestRemoval(const BookRecord& book) {
    if (book.isDownloaded && !book.localPath.empty() && !pendingDownloads_.contains(book.id)) {
        bookToRemove_ = book.id;
    }
}

void LibraryView::deleteLocalDownload() {
    BookRecord book;
    const bool available = db_.getBook(bookToRemove_, book);
    bookToRemove_.clear();
    if (!available || !book.isDownloaded || book.localPath.empty() || pendingDownloads_.contains(book.id)) return;
#ifdef _WIN32
    const int removed = _unlink(book.localPath.c_str());
#else
    const int removed = unlink(book.localPath.c_str());
#endif
    if (removed != 0 && errno != ENOENT) {
        statusMsg_ = "Falha ao excluir o EPUB do SD.";
        return;
    }
    statusMsg_ = db_.clearBookDownload(book.id)
        ? "EPUB excluído do SD. Progresso e grifos guardados."
        : "EPUB excluído do SD. Falha ao salvar a biblioteca.";
    refresh();
}

void LibraryView::onButton(LogicalButton btn) {
    if (!bookToRemove_.empty()) {
        if (btn == LogicalButton::Confirm) deleteLocalDownload();
        else if (btn == LogicalButton::Back) bookToRemove_.clear();
        return;
    }
    const int n = static_cast<int>(books_.size());
    if (btn == LogicalButton::PagePrev) {
        showRemoteTab_ = false;
        refresh();
    } else if (btn == LogicalButton::PageNext) {
        showRemoteTab_ = true;
        refresh();
        api_.enqueueFetchCatalog();
        statusMsg_ = "Sincronizando catálogo...";
    } else if (btn == LogicalButton::QuickDrawer) {
        api_.enqueueFetchCatalog();
        statusMsg_ = "Atualizando catálogo...";
    } else if (btn == LogicalButton::MenuHud) {
        if (onOpenSettings_) onOpenSettings_();
    } else if (btn == LogicalButton::HighlightMode && n > 0) {
        requestRemoval(books_[static_cast<size_t>(selectedIdx_)]);
    } else if (btn == LogicalButton::Confirm && n > 0) {
        triggerPrimaryAction(books_[static_cast<size_t>(selectedIdx_)]);
    } else if (btn == LogicalButton::Right && n > 0) {
        selectedIdx_ = std::min(n - 1, selectedIdx_ + 1);
    } else if (btn == LogicalButton::Left && n > 0) {
        selectedIdx_ = std::max(0, selectedIdx_ - 1);
    } else if (btn == LogicalButton::Down && n > 0) {
        int cols = (config_.rotation == 0) ? 4 : 2;
        selectedIdx_ = std::min(n - 1, selectedIdx_ + cols);
    } else if (btn == LogicalButton::Up && n > 0) {
        int cols = (config_.rotation == 0) ? 4 : 2;
        selectedIdx_ = std::max(0, selectedIdx_ - cols);
    }
}

void LibraryView::onTap(int lx, int ly) {
    for (const auto& hb : hitBoxes_) {
        if (lx >= hb.rect.x && lx < hb.rect.x + hb.rect.w &&
            ly >= hb.rect.y && ly < hb.rect.y + hb.rect.h) {
            hb.action();
            return;
        }
    }
}

void LibraryView::render(Renderer& r) {
    hitBoxes_.clear();
    const OledTheme& th = getTheme(config_.themeIndex);
    auto& atlas = r.atlas();
    const int W = r.logicalWidth();
    const int H = r.logicalHeight();

    const bool portrait = (W < 900);
    const int headerH = portrait ? 116 : 68;

    // Header bar
    r.fillRect({0, 0, W, headerH}, th.surface);
    r.drawLine(0, headerH, W, headerH, th.border);
    atlas.drawText("Switch Reader " SR_VERSION, FontStyle::SansBold, 20, 24, 42, th.text);

    // Tabs (second row in portrait so nothing overlaps at 720px width)
    SDL_Rect tabLocal = portrait ? SDL_Rect{24, 66, (W - 60) / 2, 38} : SDL_Rect{248, 16, 175, 36};
    SDL_Rect tabRemote = portrait ? SDL_Rect{36 + (W - 60) / 2, 66, (W - 60) / 2, 38} : SDL_Rect{434, 16, 185, 36};
    r.fillRect(tabLocal, !showRemoteTab_ ? th.accent : th.surfaceAlt);
    r.fillRect(tabRemote, showRemoteTab_ ? th.accent : th.surfaceAlt);
    Color tabLocalTxt = !showRemoteTab_ ? Color{255, 255, 255, 255} : th.text;
    Color tabRemoteTxt = showRemoteTab_ ? Color{255, 255, 255, 255} : th.text;
    atlas.drawTextClipped("Meus Livros", FontStyle::SansBold, 16, tabLocal.x + 24, tabLocal.y + 9, tabLocal.w - 28, tabLocalTxt);
    atlas.drawTextClipped("Catálogo Online", FontStyle::SansBold, 16, tabRemote.x + 20, tabRemote.y + 9, tabRemote.w - 24, tabRemoteTxt);
    hitBoxes_.push_back({tabLocal, [this]() { showRemoteTab_ = false; refresh(); }});
    hitBoxes_.push_back({tabRemote, [this]() { showRemoteTab_ = true; refresh(); api_.enqueueFetchCatalog(); statusMsg_ = "Sincronizando catálogo..."; }});

    // Right actions
    SDL_Rect btnSync {W - 264, 16, 118, 36};
    SDL_Rect btnCfg {W - 136, 16, 114, 36};
    r.fillRect(btnSync, th.surfaceAlt);
    r.drawRect(btnSync, th.border);
    r.fillRect(btnCfg, th.surfaceAlt);
    r.drawRect(btnCfg, th.border);
    atlas.drawTextClipped("Sincronizar", FontStyle::SansRegular, 16, btnSync.x + 15, btnSync.y + 9, btnSync.w - 18, th.text);
    atlas.drawTextClipped("Configurar", FontStyle::SansRegular, 16, btnCfg.x + 16, btnCfg.y + 9, btnCfg.w - 18, th.text);
    hitBoxes_.push_back({btnSync, [this]() { api_.enqueueFetchCatalog(); statusMsg_ = "Sincronizando catálogo..."; }});
    hitBoxes_.push_back({btnCfg, [this]() { if (onOpenSettings_) onOpenSettings_(); }});

    // Books grid
    const int padX = 28;
    const int startY = headerH + 20;
    const int cols = (W >= 1000) ? 4 : 2;
    const int gap = 18;
    const int cardW = (W - padX * 2 - gap * (cols - 1)) / cols;
    const int cardH = 248;

    if (books_.empty()) {
        std::string emptyMsg = showRemoteTab_
            ? "Catálogo vazio. Configure o servidor e toque em Sincronizar."
            : "Nenhum livro baixado. Abra Catálogo Online ou copie .epub em /books/.";
        atlas.drawTextClipped(emptyMsg, FontStyle::SansRegular, 19, 32, H / 2 - 14, W - 64, th.muted);
    } else {
        std::string activeDlId = api_.activeDownloadBookId();
        float dlProg = api_.downloadProgress();
        int startIdx = 0;
        int maxRows = std::max(1, (H - startY - 56) / (cardH + gap));
        int maxVisible = cols * maxRows;
        if (selectedIdx_ >= maxVisible) {
            startIdx = ((selectedIdx_ / cols) - maxRows + 1) * cols;
        }

        for (int i = startIdx; i < static_cast<int>(books_.size()) && (i - startIdx) < maxVisible; ++i) {
            const BookRecord& b = books_[static_cast<size_t>(i)];
            int slot = i - startIdx;
            int col = slot % cols;
            int row = slot / cols;
            SDL_Rect card {padX + col * (cardW + gap), startY + row * (cardH + gap), cardW, cardH};

            r.fillRect(card, th.surface);
            r.drawRect(card, (i == selectedIdx_) ? th.accent : th.border);
            if (i == selectedIdx_) {
                r.drawRect({card.x + 1, card.y + 1, card.w - 2, card.h - 2}, th.accent);
            }

            // Cover box
            SDL_Rect cov {card.x + 14, card.y + 14, 96, 144};
            r.fillRect(cov, th.surfaceAlt);
            if (b.hasCover) {
                std::string covPath = platform_.coversDir() + b.id + ".jpg";
                SDL_Texture* tex = r.loadCover(covPath);
                if (tex) {
                    SDL_RenderCopy(r.sdl(), tex, nullptr, &cov);
                } else {
                    atlas.drawTextClipped("EPUB", FontStyle::SansBold, 16, cov.x + 26, cov.y + 62, cov.w - 30, th.muted);
                }
            } else {
                atlas.drawTextClipped("EPUB", FontStyle::SansBold, 16, cov.x + 26, cov.y + 62, cov.w - 30, th.muted);
            }

            // Text info
            int tx = cov.x + cov.w + 12;
            int tw = card.x + card.w - tx - 12;
            atlas.drawTextClipped(b.title, FontStyle::SansBold, 16, tx, card.y + 16, tw, th.text);
            atlas.drawTextClipped(b.author, FontStyle::SansRegular, 14, tx, card.y + 44, tw, th.muted);
            atlas.drawTextClipped(formatSize(b.fileSize), FontStyle::SansRegular, 13, tx, card.y + 70, tw, th.muted);
            if (b.chapterCount > 0) {
                atlas.drawTextClipped(std::to_string(b.chapterCount) + " cap.", FontStyle::SansRegular, 13, tx, card.y + 92, tw, th.muted);
            }

            if (b.isDownloaded || b.readingTimeMs > 0) {
                const uint64_t minutes = b.readingTimeMs / 60000;
                const std::string time = std::to_string(minutes / 60) + " h " +
                    (minutes % 60 < 10 ? "0" : "") + std::to_string(minutes % 60) + " min";
                atlas.drawTextClipped("Leitura", FontStyle::SansRegular, 13, tx, card.y + 118, tw, th.muted);
                atlas.drawTextClipped(time, FontStyle::SansBold, 15, tx, card.y + 138, tw, th.text);
            }

            // Progress bar
            SDL_Rect pbar {card.x + 14, card.y + 174, card.w - 28, 6};
            r.fillRect(pbar, th.surfaceAlt);
            float fillRatio = (activeDlId == b.id) ? dlProg : (b.percent / 100.0f);
            fillRatio = std::clamp(fillRatio, 0.0f, 1.0f);
            if (fillRatio > 0.0f) {
                r.fillRect({pbar.x, pbar.y, static_cast<int>(pbar.w * fillRatio), pbar.h}, th.accent);
            }

            // Status / Action button
            SDL_Rect actBtn {card.x + 14, card.y + 194, card.w - 28, 38};
            if (b.isDownloaded) {
                actBtn.w -= 84;
                SDL_Rect removeBtn {actBtn.x + actBtn.w + 8, actBtn.y, 76, actBtn.h};
                r.fillRect(removeBtn, th.surfaceAlt);
                r.drawRect(removeBtn, th.border);
                atlas.drawTextClipped("Excluir", FontStyle::SansBold, 14,
                                      removeBtn.x + 10, removeBtn.y + 10, removeBtn.w - 18, th.text);
                hitBoxes_.push_back({removeBtn, [this, i, b]() {
                    selectedIdx_ = i;
                    requestRemoval(b);
                }});
            }
            std::string actLabel = "Baixar";
            if (activeDlId == b.id) {
                actLabel = "Baixando " + std::to_string(static_cast<int>(dlProg * 100)) + "%";
            } else if (pendingDownloads_.contains(b.id)) {
                actLabel = "Na fila";
            } else if (b.isDownloaded) {
                actLabel = (b.percent > 0.5f)
                    ? ("Continuar (" + std::to_string(static_cast<int>(b.percent)) + "%)")
                    : "Ler";
            }
            r.fillRect(actBtn, b.isDownloaded ? th.accent : th.surfaceAlt);
            r.drawRect(actBtn, th.border);
            atlas.drawTextClipped(actLabel, FontStyle::SansBold, 15, actBtn.x + 14, actBtn.y + 10, actBtn.w - 20,
                                  b.isDownloaded ? Color{255, 255, 255, 255} : th.text);

            hitBoxes_.push_back({card, [this, i, b]() {
                selectedIdx_ = i;
                triggerPrimaryAction(b);
            }});
        }
    }

    // Bottom status bar
    r.fillRect({0, H - 44, W, 44}, th.surface);
    r.drawLine(0, H - 44, W, H - 44, th.border);
    std::string footerLeft = statusMsg_.empty()
        ? "A: Abrir/Baixar   X: Excluir do SD   L/R: Abas   Y: Configurar"
        : statusMsg_;
    atlas.drawTextClipped(footerLeft, FontStyle::SansRegular, 14, 24, H - 30, W - 180, th.muted);

    char batBuf[32];
    std::snprintf(batBuf, sizeof(batBuf), "Bat %d%%%s", platform_.getBatteryPercent(),
                  platform_.isBatteryCharging() ? "+" : "");
    atlas.drawTextClipped(batBuf, FontStyle::SansRegular, 14, W - 110, H - 30, 95, th.muted);

    BookRecord book;
    if (!bookToRemove_.empty() && db_.getBook(bookToRemove_, book)) {
        hitBoxes_.clear();
        const SDL_Rect dialog {(W - 480) / 2, (H - 190) / 2, 480, 190};
        r.fillRect(dialog, th.surface);
        r.drawRect(dialog, th.accent);
        atlas.drawTextClipped("Excluir EPUB do SD?", FontStyle::SansBold, 20,
                              dialog.x + 20, dialog.y + 22, dialog.w - 40, th.text);
        atlas.drawTextClipped(book.title, FontStyle::SansRegular, 16,
                              dialog.x + 20, dialog.y + 62, dialog.w - 40, th.text);
        const char* help = book.isLocalOnly
            ? "Arquivo local. Guarde uma cópia se quiser recuperá-lo."
            : "O livro poderá ser baixado novamente pelo catálogo.";
        atlas.drawTextClipped(help, FontStyle::SansRegular, 14,
                              dialog.x + 20, dialog.y + 94, dialog.w - 40, th.muted);

        const SDL_Rect cancel {dialog.x + 20, dialog.y + 132, 186, 38};
        const SDL_Rect confirm {dialog.x + 274, dialog.y + 132, 186, 38};
        r.fillRect(cancel, th.surfaceAlt);
        r.fillRect(confirm, th.accent);
        atlas.drawTextClipped("B  Cancelar", FontStyle::SansBold, 15,
                              cancel.x + 14, cancel.y + 11, cancel.w - 28, th.text);
        atlas.drawTextClipped("A  Excluir", FontStyle::SansBold, 15,
                              confirm.x + 14, confirm.y + 11, confirm.w - 28, Color{255, 255, 255, 255});
        hitBoxes_.push_back({cancel, [this]() { bookToRemove_.clear(); }});
        hitBoxes_.push_back({confirm, [this]() { deleteLocalDownload(); }});
    }
}

} // namespace sr
