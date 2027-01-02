#include "SettingsView.hpp"

#include "../core/ApiClient.hpp"
#include "../platform/IPlatform.hpp"
#include "../render/Renderer.hpp"
#include "../render/Theme.hpp"

#include <algorithm>
#include <cstdio>

namespace sr {

SettingsView::SettingsView(IPlatform& platform, ApiClient& api, AppConfig& config)
    : platform_(platform), api_(api), config_(config) {}

void SettingsView::onButton(LogicalButton btn) {
    if (btn == LogicalButton::Back || btn == LogicalButton::Exit) {
        if (onBack_) onBack_();
        return;
    }
    const int n = static_cast<int>(rowActions_.size());
    if (n <= 0) return;
    if (btn == LogicalButton::Down) {
        selectedRow_ = (selectedRow_ + 1) % n;
    } else if (btn == LogicalButton::Up) {
        selectedRow_ = (selectedRow_ - 1 + n) % n;
    } else if (btn == LogicalButton::Confirm) {
        if (selectedRow_ >= 0 && selectedRow_ < n && rowActions_[static_cast<size_t>(selectedRow_)]) {
            rowActions_[static_cast<size_t>(selectedRow_)]();
        }
    }
}

void SettingsView::onTap(int lx, int ly) {
    for (const auto& hb : hitBoxes_) {
        if (lx >= hb.rect.x && lx < hb.rect.x + hb.rect.w &&
            ly >= hb.rect.y && ly < hb.rect.y + hb.rect.h) {
            hb.action();
            return;
        }
    }
}

void SettingsView::render(Renderer& r) {
    hitBoxes_.clear();
    rowActions_.clear();
    const OledTheme& th = getTheme(config_.themeIndex);
    auto& atlas = r.atlas();
    const int W = r.logicalWidth();
    const int H = r.logicalHeight();

    r.fillRect({0, 0, W, 68}, th.surface);
    r.drawLine(0, 68, W, 68, th.border);

    SDL_Rect backBtn {24, 15, 118, 38};
    r.fillRect(backBtn, th.surfaceAlt);
    r.drawRect(backBtn, th.border);
    atlas.drawTextClipped("< Voltar", FontStyle::SansBold, 16, backBtn.x + 18, backBtn.y + 10, backBtn.w - 20, th.text);
    hitBoxes_.push_back({backBtn, [this]() { if (onBack_) onBack_(); }});

    atlas.drawText("Configurações", FontStyle::SansBold, 22, 164, 42, th.text);

    int y = 96;
    int rowIdx = 0;
    const int cardW = W - 64;
    auto drawRow = [&](const std::string& title, const std::string& value, const std::string& btnLabel, std::function<void()> cb) {
        bool selected = (rowIdx == selectedRow_);
        SDL_Rect row {32, y, cardW, 70};
        r.fillRect(row, th.surface);
        r.drawRect(row, selected ? th.accent : th.border);
        if (selected) {
            r.drawRect({row.x + 1, row.y + 1, row.w - 2, row.h - 2}, th.accent);
        }
        atlas.drawTextClipped(title, FontStyle::SansBold, 16, row.x + 20, row.y + 12, row.w - 230, th.text);
        atlas.drawTextClipped(value, FontStyle::SansRegular, 14, row.x + 20, row.y + 38, row.w - 230, th.muted);
        SDL_Rect btn {row.x + row.w - 196, row.y + 16, 176, 38};
        r.fillRect(btn, selected ? th.accent : th.surfaceAlt);
        r.drawRect(btn, th.border);
        atlas.drawTextClipped(btnLabel, FontStyle::SansBold, 15, btn.x + 16, btn.y + 10, btn.w - 24,
                              selected ? Color{255, 255, 255, 255} : th.text);
        int capturedIdx = rowIdx;
        hitBoxes_.push_back({row, [this, capturedIdx, cb]() {
            selectedRow_ = capturedIdx;
            cb();
        }});
        rowActions_.push_back(std::move(cb));
        y += 82;
        ++rowIdx;
    };

    drawRow("URL do Servidor", config_.serverUrl, "Editar URL", [this]() {
        std::string out;
        if (platform_.promptText("Servidor Switch Reader", "Ex.: http://192.168.1.8:8080 ou https://...", config_.serverUrl, out, false, 200)) {
            config_.serverUrl = out;
            config_.save(platform_.dataDir() + "config.json");
            api_.configure(config_.serverUrl, config_.apiKey);
            statusMsg_ = "URL salva.";
        }
    });

    std::string maskedKey = config_.apiKey.empty()
        ? "(não configurada)"
        : ("Salva no Switch (" + std::string(std::min<size_t>(config_.apiKey.size(), 12), '*') + ")");
    drawRow("Senha do Servidor", maskedKey, "Digitar Senha", [this]() {
        std::string out;
        if (platform_.promptText("Senha do Servidor", "Digite sua senha fixa configurada no PC", config_.apiKey, out, true, 128)) {
            config_.apiKey = out;
            config_.save(platform_.dataDir() + "config.json");
            api_.configure(config_.serverUrl, config_.apiKey);
            statusMsg_ = "Senha salva no Switch!";
        }
    });

    drawRow("Conexão com Servidor", statusMsg_.empty() ? "Toque ou aperte A para testar /api/v1/health" : statusMsg_, "Testar agora", [this]() {
        api_.enqueueHealthCheck();
        statusMsg_ = "Testando conexão...";
    });

    std::string sleepLabel = (config_.autoSleepMinutes == 0)
        ? "Padrão do sistema"
        : (std::to_string(config_.autoSleepMinutes) + " minutos sem toque");
    drawRow("Timer de Suspensão (Auto-Sleep)", sleepLabel, "Alternar timer", [this]() {
        int next = 10;
        if (config_.autoSleepMinutes == 5) next = 10;
        else if (config_.autoSleepMinutes == 10) next = 15;
        else if (config_.autoSleepMinutes == 15) next = 30;
        else if (config_.autoSleepMinutes == 30) next = 0;
        else next = 5;
        config_.autoSleepMinutes = next;
        config_.save(platform_.dataDir() + "config.json");
    });

    drawRow("Números de linha", config_.showLineNumbers ? "Visíveis na margem esquerda" : "Ocultos",
            config_.showLineNumbers ? "Ocultar" : "Mostrar", [this]() {
        config_.showLineNumbers = !config_.showLineNumbers;
        config_.save(platform_.dataDir() + "config.json");
    });

    char infoBuf[128];
    double freeGb = static_cast<double>(platform_.getFreeSpaceBytes()) / (1024.0 * 1024.0 * 1024.0);
    std::snprintf(infoBuf, sizeof(infoBuf), "Espaço livre SD: %.2f GB  ·  Modo: %s",
                  freeGb, platform_.isAppletMode() ? "Applet (RAM reduzida)" : "Aplicação (Full RAM)");
    drawRow("Cache de Capas e Sistema", infoBuf, "Limpar capas", [this, &r]() {
        r.clearCoverCache();
        ApiClient::enforceCoverCacheLru(platform_.coversDir(), 0);
        statusMsg_ = "Cache de capas limpo.";
    });

    atlas.drawTextClipped("D-Pad + A: Selecionar   ·   B: Voltar à Biblioteca", FontStyle::SansRegular, 14, 32, H - 34, W - 64, th.muted);
}

} // namespace sr
