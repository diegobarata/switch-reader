#include "ui/App.hpp"

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    sr::App app;
    if (!app.init()) {
        return 1;
    }
    app.run();
    app.shutdown();
    return 0;
}
