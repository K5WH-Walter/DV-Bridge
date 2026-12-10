#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "MainWindow.h"

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    BridgeGui::MainWindow window;
    if (!window.Create(hInstance, nCmdShow)) {
        return 1;
    }
    return window.RunMessageLoop();
}
