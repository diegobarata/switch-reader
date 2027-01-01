#pragma once

#include "../core/Config.hpp"
#include "../core/Database.hpp"

#include <SDL2/SDL.h>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

namespace sr {

class Renderer;
class IPlatform;
class ApiClient;

enum class LogicalButton {
    Up, Down, Left, Right,
    Confirm, Back,
    PagePrev, PageNext,
    MenuHud, HighlightMode,
    QuickDrawer, Rotate,
    Exit
};

class LibraryView {
public:
    LibraryView(IPlatform& platform, Database& db, ApiClient& api, AppConfig& config);

    void refresh();
    void scanLocalBooks();

    void setOnOpenBook(std::function<void(const BookRecord&)> cb) { onOpenBook_ = std::move(cb); }
    void setOnOpenSettings(std::function<void()> cb) { onOpenSettings_ = std::move(cb); }
    void setStatus(const std::string& msg) { statusMsg_ = msg; }
    void finishDownload(const std::string& bookId) { pendingDownloads_.erase(bookId); }

    void onButton(LogicalButton btn);
    void onTap(int lx, int ly);
    void render(Renderer& r);

private:
    struct HitBox {
        SDL_Rect rect;
        std::function<void()> action;
    };

    void triggerPrimaryAction(const BookRecord& b);
    void requestRemoval(const BookRecord& b);
    void deleteLocalDownload();

    IPlatform& platform_;
    Database& db_;
    ApiClient& api_;
    AppConfig& config_;

    std::vector<BookRecord> books_;
    bool showRemoteTab_ = false;
    int selectedIdx_ = 0;
    std::string statusMsg_;
    std::string bookToRemove_;
    std::unordered_set<std::string> pendingDownloads_;
    std::vector<HitBox> hitBoxes_;

    std::function<void(const BookRecord&)> onOpenBook_;
    std::function<void()> onOpenSettings_;
};

} // namespace sr
