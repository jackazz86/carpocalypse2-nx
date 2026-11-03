#include "nx_sdl.h"

#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <switch.h>
#include <unistd.h>

#include "nx.h"
#include "nx_input.h"
#include "nx_hwrend.h"
#include "nx_platform.h"

#include "errors.h"
#include "globvars.h"
#include "loading.h"
#include "main.h"
#include "pedestrn.h"

extern int carpocalypse2_MenuQuitRequested(void);
extern void carpocalypse2_RequestQuit(void);

static void carpocalypse2_SignalHandler(int sig) {
    (void)sig;
    carpocalypse2_RequestQuit();
}

int main(int argc, char *argv[]) {
    int i;
    char *path;

    signal(SIGINT, carpocalypse2_SignalHandler);
    signal(SIGTERM, carpocalypse2_SignalHandler);

    gAFE = 0;
    SetDefaultPedFolderNames();
    for (i = 1; i < argc; i++) {
        if (SDL_strcmp(argv[i], "-NOCUTSCENE") == 0 || SDL_strcmp(argv[i], "-NOCUTSCENES") == 0) {
            gNoCutscenes = 1;
        } else if (SDL_strcmp(argv[i], "-ZOMBIE") == 0) {
            ConfigurePedZombiePaths();
        } else if (SDL_strcmp(argv[i], "-BLOOD") == 0) {
            ConfigurePedBloodPaths();
        } else if (SDL_strcmp(argv[i], "-ALIEN") == 0) {
            ConfigurePedAlienPaths();
        } else if (SDL_strcmp(argv[i], "-AFE") == 0) {
            gAFE = 1;
//        } else if (SDL_strcmp(argv[i], "-SCALEMOUSE") == 0) {
//            gScaleMouse = 1;
        } else {
            dr_dprintf("Unknown argument: \"%s\"", argv[i]);
            return 1;
        }
    }

    /* Everything the game reads and writes lives next to the NRO on the SD card. */
    mkdir("sdmc:/switch/carpocalypse2", 0777);
    if (chdir("sdmc:/switch/carpocalypse2") != 0) {
        return 1;
    }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_Init failed (%s)", SDL_GetError());
        return 1;
    }
    NXInitPad();

    path = SDL_GetCurrentDirectory();
    if (path == NULL) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_GetCurrentDirectory() failed");
        SDL_Quit();
        return 1;
    }
    SDL_strlcpy(gPathNetworkIni, path, SDL_arraysize(gPathNetworkIni));
    SDL_free(path);

    g_PerformanceFrequency = SDL_GetPerformanceFrequency();

    g_SDL_Window = SDL_CreateWindow("carpocalypse2", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 640, 480, SDL_WINDOW_FULLSCREEN | carpocalypse2_RendererWindowFlags());
    if (g_SDL_Window == NULL) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_CreateWindow failed (%s)", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    gHWnd = g_SDL_Window;

    const char* args[] = { "carpocalypse2", NULL };

    GameMain(1, args);

    SDL_Quit();
    return 0;
}
