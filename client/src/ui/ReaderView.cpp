#include "ReaderView.hpp"

#include "../core/ApiClient.hpp"
#include "../platform/IPlatform.hpp"
#include "../render/Renderer.hpp"
#include "../render/Theme.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace sr {

ReaderView::ReaderView(IPlatform& platform, Database& db, ApiClient& api, AppConfig& config)
    : platform_(platform), db_(db), api_(api), config_(config) {}

bool ReaderView::openBook(const BookRecord& book, Renderer& r) {
    closeBook();
    if (!epub_.open(book.localPath)) {
        return false;
    }
    book_ = book;
    book_.chapterCount = epub_.chapterCount();
    hudVisible_ = false;
    panel_ = HudPanel::None;
    selectedHighlight_ = 0;
    selectionActive_ = false;
    cursorMode_ = false;
    while (!backStack_.empty()) backStack_.pop();

    int startChap = std::clamp(book.chapterIdx, 0, std::max(0, epub_.chapterCount() - 1));
    unsavedReadingMs_ = 0;
    loadChapter(startChap, book.charOffset, r);
    if (!book_.isLocalOnly) api_.enqueueSyncHighlights(book_.id, db_.listPendingHighlights(book_.id));
    lastTickMs_ = SDL_GetTicks();
    return true;
}

void ReaderView::closeBook() {
    if (!epub_.isOpen()) return;
    persistProgress();
    syncNow();
    epub_.close();
    pages_.clear();
    chapter_.blocks.clear();
    chapterHighlights_.clear();
}

void ReaderView::loadChapter(int chapterIdx, uint32_t anchorCp, Renderer& r) {
    chapterIdx = std::clamp(chapterIdx, 0, std::max(0, epub_.chapterCount() - 1));
    chapter_ = epub_.loadChapter(chapterIdx);
    book_.chapterIdx = chapterIdx;
    chapterHighlights_ = db_.listHighlights(book_.id, chapterIdx, false);
    selectionActive_ = false;
    cursorMode_ = false;

    LayoutParams lp;
    lp.viewportW = r.logicalWidth();
    lp.viewportH = r.logicalHeight();
    lp.marginH = config_.marginH;
    lp.marginTop = 44;
    lp.marginBottom = 46;
    lp.fontSize = config_.fontSize;
    lp.lineHeight = config_.lineHeight;
    lp.twoColumns = config_.twoColumns;

    pages_ = paginateChapter(chapter_, lp, r.atlas());
    pageIdx_ = findPageForOffset(pages_, anchorCp);
    persistProgress();
}

void ReaderView::relayout(Renderer& r, bool preserveOffset) {
    if (!epub_.isOpen()) return;
    uint32_t anchor = 0;
    if (preserveOffset && !pages_.empty() && pageIdx_ >= 0 && pageIdx_ < static_cast<int>(pages_.size())) {
        anchor = pages_[static_cast<size_t>(pageIdx_)].firstCp;
    }

    LayoutParams lp;
    lp.viewportW = r.logicalWidth();
    lp.viewportH = r.logicalHeight();
    lp.marginH = config_.marginH;
    lp.marginTop = 44;
    lp.marginBottom = 46;
    lp.fontSize = config_.fontSize;
    lp.lineHeight = config_.lineHeight;
    lp.twoColumns = config_.twoColumns;

    pages_ = paginateChapter(chapter_, lp, r.atlas());
    pageIdx_ = findPageForOffset(pages_, anchor);
    persistProgress();
}

void ReaderView::persistProgress() {
    if (!epub_.isOpen()) return;
    uint32_t cp = 0;
    if (!pages_.empty() && pageIdx_ >= 0 && pageIdx_ < static_cast<int>(pages_.size())) {
        cp = pages_[static_cast<size_t>(pageIdx_)].firstCp;
    }
    int totalChaps = std::max(1, epub_.chapterCount());
    float chapFrac = pages_.empty() ? 0.0f : (static_cast<float>(pageIdx_ + 1) / static_cast<float>(pages_.size()));
    float pct = ((static_cast<float>(book_.chapterIdx) + chapFrac) / static_cast<float>(totalChaps)) * 100.0f;
    pct = std::clamp(pct, 0.0f, 100.0f);

    book_.charOffset = cp;
    book_.percent = pct;
    book_.progressUpdatedAt = Database::utcNowIso();
    book_.dirtyProgress = true;
    if (db_.saveProgress(book_)) unsavedReadingMs_ = 0;
}

void ReaderView::applyPaperMode(PaperMode mode) {
    config_.applyPaperPreset(mode);
    if (mode != PaperMode::Manual) {
        platform_.setAutoBrightness(false);
        platform_.setHardwareBrightness(config_.brightness);
        toastMsg_ = (mode == PaperMode::PaperDay)
            ? "Modo Papel Dia ativado (brilho, luz azul e contraste calibrados)"
            : "Modo Papel Noite ativado (baixa luz, zero azul e contraste macio)";
        toastUntilMs_ = SDL_GetTicks() + 2600;
    }
    config_.save(platform_.dataDir() + "config.json");
}

void ReaderView::syncNow() {
    if (book_.isLocalOnly) return;
    if (book_.dirtyProgress) api_.enqueueSyncProgress(book_);
    auto pending = db_.listPendingHighlights(book_.id);
    if (!pending.empty()) api_.enqueueSyncHighlights(book_.id, pending);
}

void ReaderView::refreshHighlights(const std::string& bookId) {
    if (epub_.isOpen() && book_.id == bookId) {
        chapterHighlights_ = db_.listHighlights(book_.id, book_.chapterIdx);
    }
}

void ReaderView::removeHighlight(const std::string& uuid) {
    if (db_.softDeleteHighlight(uuid, Database::utcNowIso())) {
        refreshHighlights(book_.id);
        if (!book_.isLocalOnly) api_.enqueueSyncHighlights(book_.id, db_.listPendingHighlights(book_.id));
        toastMsg_ = "Grifo removido.";
    } else {
        toastMsg_ = "Falha ao remover o grifo.";
    }
    toastUntilMs_ = SDL_GetTicks() + 2200;
}

void ReaderView::nextPage(Renderer& r) {
    if (pageIdx_ + 1 < static_cast<int>(pages_.size())) {
        ++pageIdx_;
        selectionActive_ = false;
        cursorMode_ = false;
        persistProgress();
    } else if (book_.chapterIdx + 1 < epub_.chapterCount()) {
        loadChapter(book_.chapterIdx + 1, 0, r);
    }
}

void ReaderView::prevPage(Renderer& r) {
    if (pageIdx_ > 0) {
        --pageIdx_;
        selectionActive_ = false;
        cursorMode_ = false;
        persistProgress();
    } else if (book_.chapterIdx > 0) {
        loadChapter(book_.chapterIdx - 1, 0xFFFFFFFFU, r);
    }
}

void ReaderView::jumpTo(int chapterIdx, uint32_t cpOffset, Renderer& r, bool pushHistory) {
    if (pushHistory) {
        uint32_t curCp = pages_.empty() ? 0 : pages_[static_cast<size_t>(pageIdx_)].firstCp;
        backStack_.push({book_.chapterIdx, curCp});
    }
    loadChapter(chapterIdx, cpOffset, r);
}

int ReaderView::hitTestWord(int lx, int ly) const {
    if (pages_.empty() || pageIdx_ < 0 || pageIdx_ >= static_cast<int>(pages_.size())) return -1;
    const auto& words = pages_[static_cast<size_t>(pageIdx_)].words;
    for (size_t i = 0; i < words.size(); ++i) {
        const SDL_Rect& wr = words[i].rect;
        if (lx >= wr.x - 4 && lx <= wr.x + wr.w + 4 && ly >= wr.y - 2 && ly <= wr.y + wr.h + 2) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void ReaderView::createHighlightFromSelection(int colorId) {
    if (!selectionActive_ || pages_.empty()) return;
    const auto& words = pages_[static_cast<size_t>(pageIdx_)].words;
    if (words.empty()) return;
    int a = std::clamp(std::min(selAnchorWord_, selEndWord_), 0, static_cast<int>(words.size()) - 1);
    int b = std::clamp(std::max(selAnchorWord_, selEndWord_), 0, static_cast<int>(words.size()) - 1);

    uint32_t startCp = words[static_cast<size_t>(a)].cpStart;
    uint32_t endCp = words[static_cast<size_t>(b)].cpEnd;

    HighlightRecord h;
    h.uuid = Database::generateUuid();
    h.bookId = book_.id;
    h.chapterIdx = book_.chapterIdx;
    h.startChar = startCp;
    h.endChar = endCp;
    h.colorId = std::clamp(colorId, 0, 3);
    h.quoteText = extractCodepointRange(chapter_, startCp, endCp);
    h.createdAt = Database::utcNowIso();
    h.updatedAt = h.createdAt;
    h.syncStatus = 1;

    db_.upsertHighlight(h);
    chapterHighlights_ = db_.listHighlights(book_.id, book_.chapterIdx, false);
    selectionActive_ = false;
    cursorMode_ = false;
    toastMsg_ = "Trecho grifado!";
    toastUntilMs_ = SDL_GetTicks() + 2200;
    if (!book_.isLocalOnly) {
        api_.enqueueSyncHighlights(book_.id, {h});
    }
}

void ReaderView::onButton(LogicalButton btn, Renderer& r) {
    if (btn == LogicalButton::Exit) {
        closeBook();
        if (onClose_) onClose_();
        return;
    }

    if (btn == LogicalButton::Rotate) {
        int next = (config_.rotation == 0) ? 90 : (config_.rotation == 90 ? 270 : 0);
        config_.rotation = next;
        r.setRotation(next);
        relayout(r, true);
        config_.save(platform_.dataDir() + "config.json");
        return;
    }

    // Cursor highlight selection via Joy-Con
    if (cursorMode_ && !pages_.empty()) {
        int maxW = static_cast<int>(pages_[static_cast<size_t>(pageIdx_)].words.size()) - 1;
        if (maxW < 0) { cursorMode_ = false; return; }
        if (btn == LogicalButton::Right || btn == LogicalButton::Down) {
            cursorWordIdx_ = std::min(maxW, cursorWordIdx_ + 1);
            if (selectionActive_) selEndWord_ = cursorWordIdx_;
            return;
        }
        if (btn == LogicalButton::Left || btn == LogicalButton::Up) {
            cursorWordIdx_ = std::max(0, cursorWordIdx_ - 1);
            if (selectionActive_) selEndWord_ = cursorWordIdx_;
            return;
        }
        if (btn == LogicalButton::Confirm) {
            if (!selectionActive_) {
                selectionActive_ = true;
                selAnchorWord_ = cursorWordIdx_;
                selEndWord_ = cursorWordIdx_;
            } else {
                createHighlightFromSelection(0);
            }
            return;
        }
        if (btn == LogicalButton::Back) {
            cursorMode_ = false;
            selectionActive_ = false;
            return;
        }
    }

    if (btn == LogicalButton::MenuHud) {
        hudVisible_ = !hudVisible_;
        if (!hudVisible_) panel_ = HudPanel::None;
        return;
    }

    if (btn == LogicalButton::QuickDrawer) {
        hudVisible_ = true;
        panel_ = (panel_ == HudPanel::Toc) ? HudPanel::Highlights : HudPanel::Toc;
        selectionActive_ = false;
        cursorMode_ = false;
        return;
    }

    if (panel_ == HudPanel::Highlights &&
        (btn == LogicalButton::Up || btn == LogicalButton::Down ||
         btn == LogicalButton::Confirm || btn == LogicalButton::HighlightMode)) {
        const auto highlights = db_.listHighlights(book_.id);
        if (!highlights.empty()) {
            const int last = static_cast<int>(highlights.size()) - 1;
            selectedHighlight_ = std::clamp(selectedHighlight_, 0, last);
            if (btn == LogicalButton::Up) {
                selectedHighlight_ = std::max(0, selectedHighlight_ - 1);
            } else if (btn == LogicalButton::Down) {
                selectedHighlight_ = std::min(last, selectedHighlight_ + 1);
            } else if (btn == LogicalButton::HighlightMode) {
                removeHighlight(highlights[selectedHighlight_].uuid);
            } else {
                const auto& highlight = highlights[selectedHighlight_];
                jumpTo(highlight.chapterIdx, highlight.startChar, r);
                panel_ = HudPanel::None;
                hudVisible_ = false;
            }
        }
        return;
    }

    if (btn == LogicalButton::HighlightMode) {
        if (!pages_.empty() && !pages_[static_cast<size_t>(pageIdx_)].words.empty()) {
            cursorMode_ = true;
            selectionActive_ = false;
            cursorWordIdx_ = 0;
            toastMsg_ = "Modo Grifo: D-Pad + A (início/fim) | B cancelar";
            toastUntilMs_ = SDL_GetTicks() + 3000;
        }
        return;
    }

    if (btn == LogicalButton::Back) {
        if (selectionActive_) {
            selectionActive_ = false;
        } else if (panel_ != HudPanel::None) {
            panel_ = HudPanel::None;
        } else if (hudVisible_) {
            hudVisible_ = false;
        } else if (!backStack_.empty()) {
            JumpPos prev = backStack_.top();
            backStack_.pop();
            jumpTo(prev.chapterIdx, prev.charOffset, r, false);
        } else {
            closeBook();
            if (onClose_) onClose_();
        }
        return;
    }

    if (btn == LogicalButton::PageNext || btn == LogicalButton::Right || btn == LogicalButton::Confirm) {
        if (!hudVisible_) nextPage(r);
    } else if (btn == LogicalButton::PagePrev || btn == LogicalButton::Left) {
        if (!hudVisible_) prevPage(r);
    } else if (btn == LogicalButton::Up) {
        if (hudVisible_) {
            config_.fontSize = std::min(44, config_.fontSize + 2);
            relayout(r, true);
        }
    } else if (btn == LogicalButton::Down) {
        if (hudVisible_) {
            config_.fontSize = std::max(16, config_.fontSize - 2);
            relayout(r, true);
        }
    }
}

void ReaderView::onTouchDown(int lx, int ly) {
    touchActive_ = true;
    longPressFired_ = false;
    brightnessDrag_ = false;
    touchDownMs_ = SDL_GetTicks();
    touchStartX_ = touchCurX_ = lx;
    touchStartY_ = touchCurY_ = ly;
    dragStartBrightness_ = platform_.getHardwareBrightness();
}

void ReaderView::onTouchMove(int lx, int ly, Renderer& r) {
    if (!touchActive_) return;
    touchCurX_ = lx;
    touchCurY_ = ly;

    int dx = lx - touchStartX_;
    int dy = ly - touchStartY_;
    int edgeW = std::max(56, r.logicalWidth() / 10);

    // Edge swipe vertical brightness control on left edge
    if (!hudVisible_ && !selectionActive_ && touchStartX_ <= edgeW && std::abs(dy) > 18 && std::abs(dy) > std::abs(dx)) {
        brightnessDrag_ = true;
        float delta = -static_cast<float>(dy) / static_cast<float>(r.logicalHeight() * 0.65f);
        float target = std::clamp(dragStartBrightness_ + delta, 0.0f, 1.0f);
        platform_.setHardwareBrightness(target);
        config_.brightness = target;
        config_.autoBrightness = false;
        config_.paperMode = static_cast<int>(PaperMode::Manual);
        toastMsg_ = "Brilho manual: " + std::to_string(static_cast<int>(target * 100.0f)) + "%";
        toastUntilMs_ = SDL_GetTicks() + 1200;
    }

    if (selectionActive_) {
        int hit = hitTestWord(lx, ly);
        if (hit >= 0) selEndWord_ = hit;
    }
}

void ReaderView::onTouchUp(int lx, int ly, Renderer& r) {
    if (!touchActive_) return;
    touchActive_ = false;

    if (brightnessDrag_) {
        brightnessDrag_ = false;
        config_.save(platform_.dataDir() + "config.json");
        return;
    }

    if (longPressFired_) {
        return;
    }

    int dx = lx - touchStartX_;
    int dy = ly - touchStartY_;

    // Check HUD / selection bar hitboxes first
    if (hudVisible_ || selectionActive_) {
        for (const auto& hb : hitBoxes_) {
            if (lx >= hb.rect.x && lx < hb.rect.x + hb.rect.w &&
                ly >= hb.rect.y && ly < hb.rect.y + hb.rect.h) {
                hb.action();
                return;
            }
        }
        // Tapping another word expands highlight end
        if (selectionActive_) {
            int hit = hitTestWord(lx, ly);
            if (hit >= 0) {
                selEndWord_ = hit;
                return;
            }
            selectionActive_ = false;
            return;
        }
    }

    // Horizontal swipe page turn
    if (std::abs(dx) > 70 && std::abs(dx) > std::abs(dy)) {
        if (dx < 0) nextPage(r);
        else prevPage(r);
        return;
    }

    // Reading tap zones
    const int W = r.logicalWidth();
    if (lx < W / 3) {
        if (hudVisible_) { hudVisible_ = false; panel_ = HudPanel::None; }
        else prevPage(r);
    } else if (lx > (W * 2) / 3) {
        if (hudVisible_) { hudVisible_ = false; panel_ = HudPanel::None; }
        else nextPage(r);
    } else {
        hudVisible_ = !hudVisible_;
        if (!hudVisible_) panel_ = HudPanel::None;
    }
}

void ReaderView::onTick(uint32_t nowMs, bool active) {
    const uint32_t elapsed = nowMs - lastTickMs_;
    lastTickMs_ = nowMs;
    // A suspended app can resume without receiving any intermediate ticks.
    const bool reading = active && !hudVisible_ && elapsed < 2000 &&
                         !pages_.empty() && !pages_[pageIdx_].words.empty();
    if (reading) {
        book_.readingTimeMs += elapsed;
        unsavedReadingMs_ += elapsed;
    }
    // Time alone must not change the progress timestamp used by sync.
    if (unsavedReadingMs_ >= 60000 || (!reading && unsavedReadingMs_ > 0)) {
        if (db_.saveReadingTime(book_.id, book_.readingTimeMs)) unsavedReadingMs_ = 0;
    }

    if (touchActive_ && !brightnessDrag_ && !longPressFired_ && !hudVisible_) {
        int dist = std::abs(touchCurX_ - touchStartX_) + std::abs(touchCurY_ - touchStartY_);
        if (dist < 24 && (nowMs - touchDownMs_) >= 350) {
            int hit = hitTestWord(touchCurX_, touchCurY_);
            if (hit >= 0) {
                longPressFired_ = true;
                selectionActive_ = true;
                selAnchorWord_ = hit;
                selEndWord_ = hit;
            }
        }
    }
}

void ReaderView::render(Renderer& r) {
    hitBoxes_.clear();
    const OledTheme& th = getTheme(config_.themeIndex);
    auto& atlas = r.atlas();
    const int W = r.logicalWidth();
    const int H = r.logicalHeight();

    if (pages_.empty() || pageIdx_ < 0 || pageIdx_ >= static_cast<int>(pages_.size())) {
        atlas.drawTextClipped("Capítulo vazio.", FontStyle::SerifRegular, 24, 64, H / 2, W - 128, th.muted);
        return;
    }

    const LaidOutPage& page = pages_[static_cast<size_t>(pageIdx_)];

    // 0. Matte paper fiber micro-grain & subtle page-sheet shading when enabled
    if (config_.paperTexture) {
        r.drawPaperOverlay(th.isDark);
    }

    // 1. Horizontal rules
    for (const auto& rule : page.rules) {
        r.drawLine(rule.x1, rule.y, rule.x2, rule.y, th.border);
    }

    // 2. Highlight rectangles behind text
    for (const auto& w : page.words) {
        for (const auto& hl : chapterHighlights_) {
            if (!hl.deleted && w.cpEnd > hl.startChar && w.cpStart < hl.endChar) {
                Color hc = th.highlights[std::clamp(hl.colorId, 0, 3)];
                r.fillRect({w.rect.x - 3, w.rect.y + 1, w.rect.w + 6, w.rect.h - 2}, hc);
                break;
            }
        }
    }

    // 3. Active selection / Joy-Con cursor highlight
    if (selectionActive_) {
        int a = std::min(selAnchorWord_, selEndWord_);
        int b = std::max(selAnchorWord_, selEndWord_);
        Color sc {th.accent.r, th.accent.g, th.accent.b, 95};
        for (int i = std::max(0, a); i <= std::min(b, static_cast<int>(page.words.size()) - 1); ++i) {
            const auto& wr = page.words[static_cast<size_t>(i)].rect;
            r.fillRect({wr.x - 3, wr.y + 1, wr.w + 6, wr.h - 2}, sc);
        }
    } else if (cursorMode_ && cursorWordIdx_ >= 0 && cursorWordIdx_ < static_cast<int>(page.words.size())) {
        const auto& wr = page.words[static_cast<size_t>(cursorWordIdx_)].rect;
        r.drawRect({wr.x - 3, wr.y, wr.w + 6, wr.h}, th.accent);
    }

    if (config_.showLineNumbers) {
        constexpr int size = 12;
        int lineNumber = 1;
        for (const auto& start : page.lineStarts) {
            const std::string label = std::to_string(lineNumber++);
            const int width = atlas.measureText(label, FontStyle::SansRegular, size);
            atlas.drawText(label, FontStyle::SansRegular, size, start.x - width - 6, start.y, th.muted);
        }
    }

    // 4. Draw text glyphs with calibrated optical ink contrast
    const Color inkColor = applyInkContrast(th.text, th.bg, config_.contrast);
    for (const auto& w : page.words) {
        atlas.drawText(w.text, w.style, w.fontSize, w.rect.x, w.baselineY, inkColor);
    }

    // 5. Minimal low-opacity OLED-safe footer when HUD is hidden
    if (!hudVisible_ && config_.showHudFooter) {
        Color subtle {th.muted.r, th.muted.g, th.muted.b, 115};
        const char* modePrefix = "";
        if (config_.paperMode == static_cast<int>(PaperMode::PaperDay)) modePrefix = "Papel Dia  ·  ";
        else if (config_.paperMode == static_cast<int>(PaperMode::PaperNight)) modePrefix = "Papel Noite  ·  ";
        char info[160];
        std::snprintf(info, sizeof(info), "%sCap %d/%d  ·  Pág %d/%d  ·  %d%%  ·  Bat %d%%",
                      modePrefix,
                      book_.chapterIdx + 1, std::max(1, epub_.chapterCount()),
                      pageIdx_ + 1, static_cast<int>(pages_.size()),
                      static_cast<int>(book_.percent), platform_.getBatteryPercent());
        atlas.drawTextClipped(info, FontStyle::SansRegular, 13, config_.marginH, H - 28, W - config_.marginH * 2, subtle);
    }

    // 6. Floating highlight toolbar
    if (selectionActive_) {
        SDL_Rect bar {(W - 420) / 2, H - 96, 420, 56};
        r.fillRect(bar, th.surface);
        r.drawRect(bar, th.border);
        const char* names[4] = {"Amarelo", "Verde", "Azul", "Rosa"};
        for (int c = 0; c < 4; ++c) {
            SDL_Rect sw {bar.x + 14 + c * 68, bar.y + 10, 60, 36};
            Color col = th.highlights[c];
            col.a = 220;
            r.fillRect(sw, col);
            r.drawRect(sw, th.border);
            atlas.drawTextClipped(names[c], FontStyle::SansBold, 11, sw.x + 6, sw.y + 11, sw.w - 8, Color{15, 15, 18, 255});
            hitBoxes_.push_back({sw, [this, c]() { createHighlightFromSelection(c); }});
        }
        SDL_Rect cancelBtn {bar.x + 300, bar.y + 10, 106, 36};
        r.fillRect(cancelBtn, th.surfaceAlt);
        r.drawRect(cancelBtn, th.border);
        atlas.drawTextClipped("Cancelar", FontStyle::SansRegular, 14, cancelBtn.x + 18, cancelBtn.y + 9, cancelBtn.w - 20, th.text);
        hitBoxes_.push_back({cancelBtn, [this]() { selectionActive_ = false; cursorMode_ = false; }});
    }

    // 7. Full HUD Overlay
    if (hudVisible_) {
        // Top bar
        r.fillRect({0, 0, W, 62}, th.surface);
        r.drawLine(0, 62, W, 62, th.border);

        SDL_Rect btnLib {12, 12, 98, 38};
        r.fillRect(btnLib, th.surfaceAlt);
        r.drawRect(btnLib, th.border);
        atlas.drawTextClipped("< Biblio.", FontStyle::SansBold, 14, btnLib.x + 10, btnLib.y + 10, btnLib.w - 14, th.text);
        hitBoxes_.push_back({btnLib, [this]() { closeBook(); if (onClose_) onClose_(); }});

        int titleMaxW = std::max(70, W - 510);
        atlas.drawTextClipped(book_.title, FontStyle::SansBold, 16, 118, 20, titleMaxW, th.text);

        auto addTopBtn = [&](int x, int w, const char* label, HudPanel target, bool highlightBorder = false) {
            SDL_Rect br {x, 12, w, 38};
            bool active = (panel_ == target);
            r.fillRect(br, active ? th.accent : th.surfaceAlt);
            r.drawRect(br, (active || highlightBorder) ? th.accent : th.border);
            atlas.drawTextClipped(label, FontStyle::SansBold, 14, br.x + 10, br.y + 10, br.w - 12,
                                  active ? Color{255, 255, 255, 255} : th.text);
            hitBoxes_.push_back({br, [this, target]() {
                panel_ = (panel_ == target) ? HudPanel::None : target;
                if (panel_ == HudPanel::Highlights) {
                    selectionActive_ = false;
                    cursorMode_ = false;
                }
            }});
        };

        addTopBtn(W - 380, 70, "Papel", HudPanel::Paper, config_.paperMode != 0);
        addTopBtn(W - 304, 50, "Aa", HudPanel::Typography);
        addTopBtn(W - 248, 56, "Luz", HudPanel::Light);
        addTopBtn(W - 186, 88, "Sumário", HudPanel::Toc);
        addTopBtn(W - 92,  80, "Grifos", HudPanel::Highlights);

        // Bottom scrubber bar
        r.fillRect({0, H - 72, W, 72}, th.surface);
        r.drawLine(0, H - 72, W, H - 72, th.border);

        SDL_Rect prevBtn {20, H - 54, 110, 36};
        SDL_Rect nextBtn {W - 130, H - 54, 110, 36};
        r.fillRect(prevBtn, th.surfaceAlt);
        r.fillRect(nextBtn, th.surfaceAlt);
        atlas.drawTextClipped("< Cap.", FontStyle::SansRegular, 14, prevBtn.x + 26, prevBtn.y + 9, prevBtn.w - 30, th.text);
        atlas.drawTextClipped("Cap. >", FontStyle::SansRegular, 14, nextBtn.x + 26, nextBtn.y + 9, nextBtn.w - 30, th.text);
        hitBoxes_.push_back({prevBtn, [this, &r]() { if (book_.chapterIdx > 0) loadChapter(book_.chapterIdx - 1, 0, r); }});
        hitBoxes_.push_back({nextBtn, [this, &r]() { if (book_.chapterIdx + 1 < epub_.chapterCount()) loadChapter(book_.chapterIdx + 1, 0, r); }});

        SDL_Rect scrub {150, H - 40, W - 300, 10};
        r.fillRect(scrub, th.surfaceAlt);
        float pRatio = static_cast<float>(pageIdx_ + 1) / static_cast<float>(std::max(1, static_cast<int>(pages_.size())));
        r.fillRect({scrub.x, scrub.y, static_cast<int>(scrub.w * pRatio), scrub.h}, th.accent);
        hitBoxes_.push_back({{scrub.x, scrub.y - 16, scrub.w, 42}, [this, scrub, &r]( ) {
            float rel = std::clamp(static_cast<float>(touchCurX_ - scrub.x) / static_cast<float>(scrub.w), 0.0f, 1.0f);
            pageIdx_ = std::clamp(static_cast<int>(rel * static_cast<float>(pages_.size() - 1)), 0, static_cast<int>(pages_.size()) - 1);
            persistProgress();
        }});

        char scInfo[96];
        std::snprintf(scInfo, sizeof(scInfo), "Capítulo %d/%d  ·  Página %d/%d  ·  %d%%",
                      book_.chapterIdx + 1, std::max(1, epub_.chapterCount()),
                      pageIdx_ + 1, static_cast<int>(pages_.size()), static_cast<int>(book_.percent));
        atlas.drawTextClipped(scInfo, FontStyle::SansRegular, 13, scrub.x, H - 64, scrub.w, th.muted);

        // Panel: Paper Simulation v2.0 (Papel Dia / Papel Noite + Manual Fine-Tuning)
        if (panel_ == HudPanel::Paper) {
            SDL_Rect p {W - 392, 72, 376, 336};
            r.fillRect(p, th.surface);
            r.drawRect(p, th.border);
            atlas.drawText("Modo Papel 2.0 (E-Ink)", FontStyle::SansBold, 17, p.x + 18, p.y + 30, th.text);

            std::string activeModeStr = "Status: Ajuste Manual";
            if (config_.paperMode == static_cast<int>(PaperMode::PaperDay)) activeModeStr = "Status: Papel Dia (Automático)";
            else if (config_.paperMode == static_cast<int>(PaperMode::PaperNight)) activeModeStr = "Status: Papel Noite (Automático)";
            atlas.drawTextClipped(activeModeStr, FontStyle::SansRegular, 13, p.x + 18, p.y + 42, p.w - 36, th.muted);

            SDL_Rect dayBtn {p.x + 18, p.y + 68, 162, 46};
            SDL_Rect nightBtn {p.x + 194, p.y + 68, 164, 46};
            bool isDay = (config_.paperMode == static_cast<int>(PaperMode::PaperDay));
            bool isNight = (config_.paperMode == static_cast<int>(PaperMode::PaperNight));

            r.fillRect(dayBtn, isDay ? th.accent : th.surfaceAlt);
            r.drawRect(dayBtn, isDay ? th.accent : th.border);
            atlas.drawTextClipped("Papel Dia", FontStyle::SansBold, 15, dayBtn.x + 42, dayBtn.y + 14, dayBtn.w - 46,
                                  isDay ? Color{255, 255, 255, 255} : th.text);

            r.fillRect(nightBtn, isNight ? th.accent : th.surfaceAlt);
            r.drawRect(nightBtn, isNight ? th.accent : th.border);
            atlas.drawTextClipped("Papel Noite", FontStyle::SansBold, 15, nightBtn.x + 36, nightBtn.y + 14, nightBtn.w - 40,
                                  isNight ? Color{255, 255, 255, 255} : th.text);

            hitBoxes_.push_back({dayBtn, [this]() { applyPaperMode(PaperMode::PaperDay); }});
            hitBoxes_.push_back({nightBtn, [this]() { applyPaperMode(PaperMode::PaperNight); }});

            // Contrast manual row
            atlas.drawText("Contraste tinta: " + std::to_string(static_cast<int>(config_.contrast * 100.0f + 0.5f)) + "%",
                           FontStyle::SansRegular, 15, p.x + 18, p.y + 152, th.muted);
            SDL_Rect cDec {p.x + 226, p.y + 130, 60, 34};
            SDL_Rect cInc {p.x + 296, p.y + 130, 60, 34};
            r.fillRect(cDec, th.surfaceAlt); r.fillRect(cInc, th.surfaceAlt);
            atlas.drawText("-", FontStyle::SansBold, 18, cDec.x + 25, cDec.y + 23, th.text);
            atlas.drawText("+", FontStyle::SansBold, 18, cInc.x + 23, cInc.y + 23, th.text);
            hitBoxes_.push_back({cDec, [this]() {
                config_.contrast = std::max(0.75f, config_.contrast - 0.05f);
                config_.paperMode = static_cast<int>(PaperMode::Manual);
                config_.save(platform_.dataDir() + "config.json");
            }});
            hitBoxes_.push_back({cInc, [this]() {
                config_.contrast = std::min(1.15f, config_.contrast + 0.05f);
                config_.paperMode = static_cast<int>(PaperMode::Manual);
                config_.save(platform_.dataDir() + "config.json");
            }});

            // Matte paper grain toggle
            SDL_Rect grainBtn {p.x + 18, p.y + 180, 340, 38};
            r.fillRect(grainBtn, config_.paperTexture ? th.accent : th.surfaceAlt);
            r.drawRect(grainBtn, th.border);
            atlas.drawTextClipped(config_.paperTexture ? "Textura e Fibra Fosca de Papel: ON" : "Textura e Fibra Fosca de Papel: OFF",
                                  FontStyle::SansRegular, 14, grainBtn.x + 16, grainBtn.y + 10, grainBtn.w - 22,
                                  config_.paperTexture ? Color{255, 255, 255, 255} : th.text);
            hitBoxes_.push_back({grainBtn, [this]() {
                config_.paperTexture = !config_.paperTexture;
                config_.paperMode = static_cast<int>(PaperMode::Manual);
                config_.save(platform_.dataDir() + "config.json");
            }});

            // Summary of active lighting parameters
            char sumBuf[128];
            std::snprintf(sumBuf, sizeof(sumBuf), "Luz: %d%%  ·  Luz Azul: -%d%%  ·  Dimmer: %d%%",
                          static_cast<int>(config_.brightness * 100.0f + 0.5f),
                          static_cast<int>(config_.warmFilter * 100.0f + 0.5f),
                          static_cast<int>(config_.softwareDimmer * 100.0f + 0.5f));
            atlas.drawTextClipped(sumBuf, FontStyle::SansRegular, 13, p.x + 18, p.y + 236, p.w - 36, th.muted);

            SDL_Rect openLightBtn {p.x + 18, p.y + 276, 340, 38};
            r.fillRect(openLightBtn, th.surfaceAlt);
            r.drawRect(openLightBtn, th.border);
            atlas.drawTextClipped("Ajuste Manual Completo de Luz >", FontStyle::SansBold, 14, openLightBtn.x + 42, openLightBtn.y + 10, openLightBtn.w - 50, th.text);
            hitBoxes_.push_back({openLightBtn, [this]() { panel_ = HudPanel::Light; }});
        }

        // Panel: Typography (Aa)
        if (panel_ == HudPanel::Typography) {
            SDL_Rect p {W - 392, 72, 376, 410};
            r.fillRect(p, th.surface);
            r.drawRect(p, th.border);
            atlas.drawText("Tipografia & Temas", FontStyle::SansBold, 17, p.x + 18, p.y + 32, th.text);

            // Font size
            atlas.drawText("Fonte: " + std::to_string(config_.fontSize) + "px", FontStyle::SansRegular, 15, p.x + 18, p.y + 72, th.muted);
            SDL_Rect fDec {p.x + 194, p.y + 48, 72, 34};
            SDL_Rect fInc {p.x + 280, p.y + 48, 72, 34};
            r.fillRect(fDec, th.surfaceAlt); r.fillRect(fInc, th.surfaceAlt);
            atlas.drawText("A-", FontStyle::SansBold, 16, fDec.x + 26, fDec.y + 23, th.text);
            atlas.drawText("A+", FontStyle::SansBold, 16, fInc.x + 24, fInc.y + 23, th.text);
            hitBoxes_.push_back({fDec, [this, &r]() { config_.fontSize = std::max(16, config_.fontSize - 2); relayout(r, true); config_.save(platform_.dataDir() + "config.json"); }});
            hitBoxes_.push_back({fInc, [this, &r]() { config_.fontSize = std::min(44, config_.fontSize + 2); relayout(r, true); config_.save(platform_.dataDir() + "config.json"); }});

            // 6 Themes (OLED + Paper)
            atlas.drawText("Paleta / Folha:", FontStyle::SansRegular, 15, p.x + 18, p.y + 114, th.muted);
            for (int t = 0; t < kThemeCount; ++t) {
                SDL_Rect tb {p.x + 18 + (t % 2) * 172, p.y + 126 + (t / 2) * 42, 162, 34};
                bool sel = (config_.themeIndex == t);
                r.fillRect(tb, sel ? th.accent : th.surfaceAlt);
                r.drawRect(tb, th.border);
                atlas.drawTextClipped(kThemes[t].name, FontStyle::SansRegular, 14, tb.x + 12, tb.y + 8, tb.w - 16,
                                      sel ? Color{255, 255, 255, 255} : th.text);
                hitBoxes_.push_back({tb, [this, t]() {
                    config_.themeIndex = t;
                    config_.paperMode = static_cast<int>(PaperMode::Manual);
                    config_.save(platform_.dataDir() + "config.json");
                }});
            }

            // Columns & Rotation
            SDL_Rect colBtn {p.x + 18, p.y + 266, 162, 38};
            SDL_Rect rotBtn {p.x + 190, p.y + 266, 164, 38};
            r.fillRect(colBtn, config_.twoColumns ? th.accent : th.surfaceAlt);
            r.fillRect(rotBtn, th.surfaceAlt);
            atlas.drawTextClipped(config_.twoColumns ? "2 Colunas: ON" : "1 Coluna", FontStyle::SansRegular, 14, colBtn.x + 14, colBtn.y + 10, colBtn.w - 16,
                                  config_.twoColumns ? Color{255, 255, 255, 255} : th.text);
            atlas.drawTextClipped("Girar (" + std::to_string(config_.rotation) + "°)", FontStyle::SansRegular, 14, rotBtn.x + 24, rotBtn.y + 10, rotBtn.w - 28, th.text);
            hitBoxes_.push_back({colBtn, [this, &r]() { config_.twoColumns = !config_.twoColumns; relayout(r, true); config_.save(platform_.dataDir() + "config.json"); }});
            hitBoxes_.push_back({rotBtn, [this, &r]() {
                int next = (config_.rotation == 0) ? 90 : (config_.rotation == 90 ? 270 : 0);
                config_.rotation = next; r.setRotation(next); relayout(r, true);
                config_.save(platform_.dataDir() + "config.json");
            }});

            // Footer toggle
            SDL_Rect ftBtn {p.x + 18, p.y + 314, 336, 34};
            r.fillRect(ftBtn, th.surfaceAlt);
            atlas.drawTextClipped(config_.showHudFooter ? "Rodapé discreto: Ligado" : "Rodapé discreto: Oculto (Imersivo)",
                                  FontStyle::SansRegular, 14, ftBtn.x + 16, ftBtn.y + 8, ftBtn.w - 20, th.text);
            hitBoxes_.push_back({ftBtn, [this]() { config_.showHudFooter = !config_.showHudFooter; config_.save(platform_.dataDir() + "config.json"); }});

            SDL_Rect lineBtn {p.x + 18, p.y + 358, 336, 34};
            r.fillRect(lineBtn, th.surfaceAlt);
            atlas.drawTextClipped(config_.showLineNumbers ? "Números de linha: Visíveis" : "Números de linha: Ocultos",
                                  FontStyle::SansRegular, 14, lineBtn.x + 16, lineBtn.y + 8, lineBtn.w - 20, th.text);
            hitBoxes_.push_back({lineBtn, [this]() {
                config_.showLineNumbers = !config_.showLineNumbers;
                config_.save(platform_.dataDir() + "config.json");
            }});
        }

        // Panel: Light Control (Hardware lbl + Software Dimmer + Blue-Light + Contrast)
        if (panel_ == HudPanel::Light) {
            SDL_Rect p {W - 392, 72, 376, 316};
            r.fillRect(p, th.surface);
            r.drawRect(p, th.border);
            atlas.drawText("Iluminação & Luz Azul", FontStyle::SansBold, 17, p.x + 18, p.y + 30, th.text);

            auto addStepRow = [&](int y, const std::string& label, std::function<void()> dec, std::function<void()> inc) {
                atlas.drawText(label, FontStyle::SansRegular, 15, p.x + 18, y + 22, th.muted);
                SDL_Rect bd {p.x + 226, y, 58, 34};
                SDL_Rect bi {p.x + 296, y, 58, 34};
                r.fillRect(bd, th.surfaceAlt); r.fillRect(bi, th.surfaceAlt);
                atlas.drawText("-", FontStyle::SansBold, 18, bd.x + 24, bd.y + 23, th.text);
                atlas.drawText("+", FontStyle::SansBold, 18, bi.x + 22, bi.y + 23, th.text);
                hitBoxes_.push_back({bd, std::move(dec)});
                hitBoxes_.push_back({bi, std::move(inc)});
            };

            addStepRow(p.y + 48, "Potência Luz: " + std::to_string(static_cast<int>(config_.brightness * 100.0f + 0.5f)) + "%",
                [this]() { config_.brightness = std::max(0.0f, config_.brightness - 0.08f); platform_.setHardwareBrightness(config_.brightness); config_.autoBrightness = false; config_.paperMode = 0; config_.save(platform_.dataDir() + "config.json"); },
                [this]() { config_.brightness = std::min(1.0f, config_.brightness + 0.08f); platform_.setHardwareBrightness(config_.brightness); config_.autoBrightness = false; config_.paperMode = 0; config_.save(platform_.dataDir() + "config.json"); });

            addStepRow(p.y + 94, "Dimmer Noturno: " + std::to_string(static_cast<int>(config_.softwareDimmer * 100.0f + 0.5f)) + "%",
                [this]() { config_.softwareDimmer = std::max(0.0f, config_.softwareDimmer - 0.08f); config_.paperMode = 0; config_.save(platform_.dataDir() + "config.json"); },
                [this]() { config_.softwareDimmer = std::min(0.65f, config_.softwareDimmer + 0.08f); config_.paperMode = 0; config_.save(platform_.dataDir() + "config.json"); });

            addStepRow(p.y + 140, "Corte Luz Azul: " + std::to_string(static_cast<int>(config_.warmFilter * 100.0f + 0.5f)) + "%",
                [this]() { config_.warmFilter = std::max(0.0f, config_.warmFilter - 0.08f); config_.paperMode = 0; config_.save(platform_.dataDir() + "config.json"); },
                [this]() { config_.warmFilter = std::min(0.55f, config_.warmFilter + 0.08f); config_.paperMode = 0; config_.save(platform_.dataDir() + "config.json"); });

            addStepRow(p.y + 186, "Contraste: " + std::to_string(static_cast<int>(config_.contrast * 100.0f + 0.5f)) + "%",
                [this]() { config_.contrast = std::max(0.75f, config_.contrast - 0.05f); config_.paperMode = 0; config_.save(platform_.dataDir() + "config.json"); },
                [this]() { config_.contrast = std::min(1.15f, config_.contrast + 0.05f); config_.paperMode = 0; config_.save(platform_.dataDir() + "config.json"); });

            SDL_Rect autoBtn {p.x + 18, p.y + 242, 336, 38};
            r.fillRect(autoBtn, config_.autoBrightness ? th.accent : th.surfaceAlt);
            atlas.drawTextClipped(config_.autoBrightness ? "Brilho Automático (Sensor): ON" : "Brilho Automático (Sensor): OFF",
                                  FontStyle::SansRegular, 14, autoBtn.x + 18, autoBtn.y + 10, autoBtn.w - 24,
                                  config_.autoBrightness ? Color{255, 255, 255, 255} : th.text);
            hitBoxes_.push_back({autoBtn, [this]() {
                config_.autoBrightness = !config_.autoBrightness;
                config_.paperMode = 0;
                platform_.setAutoBrightness(config_.autoBrightness);
                config_.save(platform_.dataDir() + "config.json");
            }});
        }

        // Panel: TOC
        if (panel_ == HudPanel::Toc) {
            SDL_Rect p {W - 420, 72, 400, H - 156};
            r.fillRect(p, th.surface);
            r.drawRect(p, th.border);
            atlas.drawText("Sumário", FontStyle::SansBold, 17, p.x + 18, p.y + 32, th.text);
            int y = p.y + 48;
            for (const auto& entry : epub_.toc()) {
                if (y + 38 > p.y + p.h - 10) break;
                SDL_Rect row {p.x + 12, y, p.w - 24, 34};
                bool active = (entry.chapterIndex == book_.chapterIdx);
                if (active) r.fillRect(row, th.surfaceAlt);
                atlas.drawTextClipped(entry.title, active ? FontStyle::SansBold : FontStyle::SansRegular,
                                      14, row.x + 10, row.y + 8, row.w - 18, active ? th.accent : th.text);
                hitBoxes_.push_back({row, [this, entry, &r]() {
                    jumpTo(entry.chapterIndex, 0, r);
                    panel_ = HudPanel::None;
                    hudVisible_ = false;
                }});
                y += 38;
            }
        }

        // Panel: Highlights
        if (panel_ == HudPanel::Highlights) {
            SDL_Rect p {W - 420, 72, 400, H - 156};
            r.fillRect(p, th.surface);
            r.drawRect(p, th.border);
            atlas.drawText("Grifos deste livro", FontStyle::SansBold, 17, p.x + 18, p.y + 32, th.text);
            auto allHl = db_.listHighlights(book_.id, -1, false);
            int y = p.y + 48;
            if (allHl.empty()) {
                atlas.drawTextClipped("Toque longo (ou X) para grifar.", FontStyle::SansRegular, 14, p.x + 18, y + 14, p.w - 36, th.muted);
            } else {
                const int visibleRows = std::max(1, (p.h - 96) / 58);
                const int last = static_cast<int>(allHl.size()) - 1;
                selectedHighlight_ = std::clamp(selectedHighlight_, 0, last);
                const int first = selectedHighlight_ / visibleRows * visibleRows;
                const int end = std::min(first + visibleRows, last + 1);
                for (int i = first; i < end; ++i) {
                    const auto& hl = allHl[i];
                    SDL_Rect row {p.x + 12, y, p.w - 24, 52};
                    r.fillRect(row, th.surfaceAlt);
                    if (i == selectedHighlight_) r.drawRect(row, th.accent);
                    Color stripe = th.highlights[std::clamp(hl.colorId, 0, 3)];
                    stripe.a = 255;
                    r.fillRect({row.x, row.y, 5, row.h}, stripe);
                    atlas.drawTextClipped(hl.quoteText, FontStyle::SansRegular, 13, row.x + 12, row.y + 6, row.w - 116, th.text);
                    std::string sub = "Cap " + std::to_string(hl.chapterIdx + 1);
                    if (!hl.note.empty()) sub += " · " + hl.note;
                    atlas.drawTextClipped(sub, FontStyle::SansRegular, 12, row.x + 12, row.y + 28, row.w - 116, th.muted);

                    SDL_Rect delBtn {row.x + row.w - 100, row.y + 10, 90, 32};
                    r.drawRect(delBtn, th.border);
                    atlas.drawTextClipped("Desgrifar", FontStyle::SansBold, 13,
                                          delBtn.x + 9, delBtn.y + 8, delBtn.w - 18, th.text);
                    hitBoxes_.push_back({delBtn, [this, i, uuid = hl.uuid]() {
                        selectedHighlight_ = i;
                        removeHighlight(uuid);
                    }});
                    hitBoxes_.push_back({{row.x, row.y, row.w - 100, row.h}, [this, hl, &r]() {
                        jumpTo(hl.chapterIdx, hl.startChar, r);
                        panel_ = HudPanel::None;
                        hudVisible_ = false;
                    }});
                    y += 58;
                }

                const int controlsY = p.y + p.h - 40;
                atlas.drawTextClipped("A: Ir ao trecho   X: Desgrifar", FontStyle::SansRegular, 13,
                                      p.x + 18, controlsY + 7, p.w - 114, th.muted);
                auto addPageButton = [&](int x, const char* label, int target) {
                    const SDL_Rect button {x, controlsY, 34, 28};
                    r.drawRect(button, th.border);
                    atlas.drawTextClipped(label, FontStyle::SansBold, 14,
                                          button.x + 11, button.y + 6, button.w - 16, th.text);
                    hitBoxes_.push_back({button, [this, target]() { selectedHighlight_ = target; }});
                };
                if (first > 0) addPageButton(p.x + p.w - 88, "<", first - 1);
                if (end <= last) addPageButton(p.x + p.w - 48, ">", end);
            }
        }
    }

    // Toast feedback
    if (!toastMsg_.empty() && SDL_GetTicks() < toastUntilMs_) {
        int tw = std::min(W - 48, atlas.measureText(toastMsg_, FontStyle::SansBold, 16) + 36);
        SDL_Rect tr {(W - tw) / 2, 76, tw, 40};
        r.fillRect(tr, th.surface);
        r.drawRect(tr, th.accent);
        atlas.drawTextClipped(toastMsg_, FontStyle::SansBold, 16, tr.x + 18, tr.y + 11, tr.w - 24, th.text);
    }
}

} // namespace sr
