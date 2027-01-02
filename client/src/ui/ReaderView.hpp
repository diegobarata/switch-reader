#pragma once

#include "../core/Config.hpp"
#include "../core/Database.hpp"
#include "../epub/EpubDocument.hpp"
#include "../epub/LayoutEngine.hpp"
#include "LibraryView.hpp"

#include <SDL2/SDL.h>
#include <functional>
#include <stack>
#include <string>
#include <vector>

namespace sr {

class Renderer;
class IPlatform;
class ApiClient;

class ReaderView {
public:
    ReaderView(IPlatform& platform, Database& db, ApiClient& api, AppConfig& config);

    bool openBook(const BookRecord& book, Renderer& r);
    void closeBook();
    bool isOpen() const { return epub_.isOpen(); }

    void relayout(Renderer& r, bool preserveOffset = true);

    void onButton(LogicalButton btn, Renderer& r);
    void onTouchDown(int lx, int ly);
    void onTouchMove(int lx, int ly, Renderer& r);
    void onTouchUp(int lx, int ly, Renderer& r);
    void onTick(uint32_t nowMs, bool active);

    void render(Renderer& r);
    void refreshHighlights(const std::string& bookId);
    void setOnCloseToLibrary(std::function<void()> cb) { onClose_ = std::move(cb); }

private:
    enum class HudPanel {
        None,
        Paper,
        Typography,
        Light,
        Toc,
        Highlights
    };

    struct HitBox {
        SDL_Rect rect;
        std::function<void()> action;
    };

    struct JumpPos {
        int chapterIdx;
        uint32_t charOffset;
    };

    void loadChapter(int chapterIdx, uint32_t anchorCp, Renderer& r);
    void persistProgress();
    void nextPage(Renderer& r);
    void prevPage(Renderer& r);
    void jumpTo(int chapterIdx, uint32_t cpOffset, Renderer& r, bool pushHistory = true);
    int hitTestWord(int lx, int ly) const;
    void createHighlightFromSelection(int colorId);
    void removeHighlight(const std::string& uuid);
    void applyPaperMode(PaperMode mode);
    void syncNow();

    IPlatform& platform_;
    Database& db_;
    ApiClient& api_;
    AppConfig& config_;

    BookRecord book_;
    EpubDocument epub_;
    ChapterContent chapter_;
    std::vector<LaidOutPage> pages_;
    std::vector<HighlightRecord> chapterHighlights_;
    int selectedHighlight_ = 0;
    int pageIdx_ = 0;
    uint32_t lastTickMs_ = 0;
    uint32_t unsavedReadingMs_ = 0;

    bool hudVisible_ = false;
    HudPanel panel_ = HudPanel::None;
    std::stack<JumpPos> backStack_;

    // Touch / gesture state
    bool touchActive_ = false;
    bool longPressFired_ = false;
    bool brightnessDrag_ = false;
    uint32_t touchDownMs_ = 0;
    int touchStartX_ = 0, touchStartY_ = 0;
    int touchCurX_ = 0, touchCurY_ = 0;
    float dragStartBrightness_ = 0.7f;

    // Highlight selection state
    bool selectionActive_ = false;
    int selAnchorWord_ = -1;
    int selEndWord_ = -1;
    bool cursorMode_ = false; // Joy-Con selection cursor
    int cursorWordIdx_ = 0;

    std::string toastMsg_;
    uint32_t toastUntilMs_ = 0;

    std::vector<HitBox> hitBoxes_;
    std::function<void()> onClose_;
};

} // namespace sr
