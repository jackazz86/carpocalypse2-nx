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

/* Bring-up watchdog: when the main thread stops presenting frames, record where it is stuck. */
int main(int argc, char *argv[]);
volatile unsigned gNXFrames;

/* Sampling profiler: pause the main thread now and then and record where it is. */
static void NXSampler(void* arg) {
    static u64 samples[6000][2];
    int n = 0;
    int next_dump = 600;
    Handle main_thread = envGetMainThreadHandle();

    (void)arg;
    while (gNXFrames < 40) {
        svcSleepThread(100000000LL);
    }
    while (n < 6000) {
        ThreadContext ctx;

        svcSleepThread(1000000LL);
        if (R_SUCCEEDED(svcSetThreadActivity(main_thread, ThreadActivity_Paused))) {
            if (R_SUCCEEDED(svcGetThreadContext3(&ctx, main_thread))) {
                samples[n][0] = ctx.pc.x;
                samples[n][1] = ctx.lr;
                n++;
            }
            svcSetThreadActivity(main_thread, ThreadActivity_Runnable);
        }
        if (n >= next_dump || n == 6000) {
            /* write the file again as it grows: the game may crash before the end */
            FILE* f = fopen("sdmc:/switch/carpocalypse2/profile.txt", "w");
            int i;

            next_dump += 600;
            if (f != NULL) {
                fprintf(f, "main %p samples %d\n", (void*)&main, n);
                for (i = 0; i < n; i++) {
                    fprintf(f, "%llx %llx\n", (unsigned long long)samples[i][0], (unsigned long long)samples[i][1]);
                }
                fclose(f);
            }
        }
    }
}

static void NXWatchdog(void* arg) {
    unsigned last = 0;
    int still = 0;
    Handle main_thread = envGetMainThreadHandle();

    (void)arg;
    for (;;) {
        svcSleepThread(1000000000LL);
        if (gNXFrames != last) {
            last = gNXFrames;
            still = 0;
            continue;
        }
        if (++still != 4 && still % 20 != 0) {
            continue;
        }
        {
            ThreadContext ctx;
            FILE* f;
            Result rc;
            int i;
            u64 fp;

            rc = svcSetThreadActivity(main_thread, ThreadActivity_Paused);
            if (R_SUCCEEDED(rc)) {
                rc = svcGetThreadContext3(&ctx, main_thread);
                svcSetThreadActivity(main_thread, ThreadActivity_Runnable);
            }
            f = fopen("sdmc:/switch/carpocalypse2/watchdog.txt", "a");
            if (f == NULL) {
                continue;
            }
            fprintf(f, "no frame for %d s (frames=%u). rc=0x%x main=%p\n", still, last, (unsigned)rc, (void*)&main);
            if (R_SUCCEEDED(rc)) {
                fprintf(f, "  pc=%p lr=%p sp=%p\n", (void*)ctx.pc.x, (void*)ctx.lr, (void*)ctx.sp);
                fp = ctx.fp;
                for (i = 0; i < 14 && fp != 0 && (fp & 7) == 0 && fp > 0x1000; i++) {
                    u64* frame = (u64*)fp;

                    fprintf(f, "  frame %d: ret=%p\n", i, (void*)frame[1]);
                    if (frame[0] <= fp) {
                        break;
                    }
                    fp = frame[0];
                }
            }
            fclose(f);
        }
    }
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
    {
        static Thread watchdog;
        static Thread sampler;

        if (R_SUCCEEDED(threadCreate(&watchdog, NXWatchdog, NULL, NULL, 0x8000, 0x2C, -2))) {
            threadStart(&watchdog);
        }
        if (R_SUCCEEDED(threadCreate(&sampler, NXSampler, NULL, NULL, 0x8000, 0x2C, -2))) {
            threadStart(&sampler);
        }
    }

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
