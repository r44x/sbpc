/* sbpc: launcher (default), command-line tools (--cli) and the game window (--play). */
#include "core/log.h"
#include "core/paths.h"
#include "core/fs.h"
#include "launcher/launcher.h"
#ifdef SBPC_HAVE_SDL
#include "launcher/play.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef SBPC_HAVE_SDL
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#endif

#if defined(_WIN32) && !defined(SBPC_CONSOLE)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
/* GUI builds use the WINDOWS subsystem; reattach to the parent console for CLI output.
 * (sbpc-cli.exe is a console program and doesn't need this.) */
static void attach_console(void)
{
    /* output that already goes somewhere (a pipe or a file: RecompLauncher reads the setup step's
     * progress lines this way) stays there */
    if (GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_UNKNOWN)
        return;
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
    }
}
#else
static void attach_console(void) {}
#endif

#ifdef SBPC_HAVE_SDL
/* The overlay's Restart and Back to Launcher start the program again, with the options it was started
 * with (RECOMPLAUNCHER_DATA, when set, reaches it through the environment). */
static char relaunch_exe[SBPC_PATH_MAX];
static const char *restart_args[12], *launcher_args[12];
static bool relaunch_from_launcher;

static void relaunch_lines(const char *argv0, bool portable, const char *data, const char *trace_arg, bool verbose,
                           const char *play)
{
    const char *appimage = getenv("APPIMAGE");   /* Linux AppImage: the file itself (its mount goes with us) */
    const char *base = SDL_GetBasePath();
    int n = 0;
    if (appimage && appimage[0]) {
        snprintf(relaunch_exe, sizeof relaunch_exe, "%s", appimage);
    } else {
        snprintf(relaunch_exe, sizeof relaunch_exe, "%s%s", base ? base : "", fs_basename(argv0));
#ifdef _WIN32
        if (!fs_has_ext(relaunch_exe, ".exe") && strlen(relaunch_exe) + 4 < sizeof relaunch_exe)
            strcat(relaunch_exe, ".exe");
#endif
    }
    launcher_args[n++] = relaunch_exe;
    if (portable) launcher_args[n++] = "--portable";
    if (data) { launcher_args[n++] = "--data"; launcher_args[n++] = data; }
    if (trace_arg) launcher_args[n++] = trace_arg;
    if (verbose) launcher_args[n++] = "--verbose";
    launcher_args[n] = NULL;
    for (int i = 0; i < n; i++) restart_args[i] = launcher_args[i];
    restart_args[n++] = "--play";
    restart_args[n++] = play;
    if (relaunch_from_launcher) restart_args[n++] = "--from-launcher";   /* Restart keeps Back to Launcher */
    restart_args[n] = NULL;
}
#endif

static void usage(void)
{
    printf("sbpc %s - Saturn Bomberman PC recompilation\n\n"
           "usage: sbpc [options]                 open the launcher\n"
           "       sbpc [options] --cli <cmd>     command-line tools (sbpc --cli help)\n"
           "       sbpc [options] --play <id>     play a game in a window (id: usa/jpn/eur, or a .cue/.chd path;\n"
           "                                      built: the game 'sbpc --cli prepare' built last)\n\n"
           "options:\n"
           "  --portable          keep settings/logs in ./data next to the executable\n"
           "  --data <folder>     keep settings, logs and built games in that folder (default: the\n"
           "                      RECOMPLAUNCHER_DATA variable, when set; it wins over --portable)\n"
           "  --trace=<list>      detailed logs: core,disc,launcher,cpu,vdp1,vdp2,scsp,cd,input,hooks,all\n"
           "  --verbose           debug-level logging\n",
           SBPC_VERSION_STRING);
}

int main(int argc, char **argv)
{
    bool portable = false, cli = false, verbose = false;
    const char *traces = NULL, *play = NULL, *data = NULL, *trace_arg = NULL;
    bool from_launcher = false;
    int cli_index = argc, rc;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--portable") == 0) portable = true;
        else if (strcmp(argv[i], "--verbose") == 0) verbose = true;
        else if (strcmp(argv[i], "--data") == 0 && i + 1 < argc) data = argv[++i];
        else if (strncmp(argv[i], "--data=", 7) == 0) data = argv[i] + 7;
        else if (strncmp(argv[i], "--trace=", 8) == 0) { traces = argv[i] + 8; trace_arg = argv[i]; }
        else if (strcmp(argv[i], "--cli") == 0) { cli = true; cli_index = i + 1; break; }
        else if (strcmp(argv[i], "--play") == 0 && i + 1 < argc) play = argv[++i];
        else if (strcmp(argv[i], "--from-launcher") == 0) from_launcher = true;   /* our launcher started the game */
        else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            attach_console();
            usage();
            return 0;
        } else {
            attach_console();
            fprintf(stderr, "unknown option: %s\n\n", argv[i]);
            usage();
            return 2;
        }
    }

    (void)from_launcher;   /* only the game window (SDL builds) uses it */
    (void)trace_arg;   /* only the game window's Restart uses it */
    if (cli || play)
        attach_console();

    launcher_remember_argv(argc, argv);
    if (!paths_init(portable, data)) {
        fprintf(stderr, "could not create the data folder\n");
        return 1;
    }
    if (!log_open(paths_log_dir()))
        fprintf(stderr, "warning: could not open log files in %s\n", paths_log_dir());
    if (verbose)
        log_set_level(LOG_DEBUG);
    if (traces && !log_enable_traces(traces))
        LOGW(SUB_CORE, "unknown subsystem in --trace=%s", traces);
    LOGI(SUB_CORE, "sbpc %s starting (data=%s%s)", SBPC_VERSION_STRING, paths_data_dir(),
         paths_is_portable() ? ", portable" : "");

    if (cli) {
        rc = launcher_cli(argc - cli_index, argv + cli_index);
    } else if (play) {
#ifdef SBPC_HAVE_SDL
        relaunch_from_launcher = from_launcher;
        relaunch_lines(argv[0], portable, data, trace_arg, verbose, play);
        /* Back to Launcher only for a game our launcher started (not RecompLauncher's) */
        rc = play_run(play, restart_args, from_launcher ? launcher_args : NULL);
#else
        fprintf(stderr, "--play needs a build with SDL3\n");
        rc = 2;
#endif
    } else {
#ifdef SBPC_HAVE_SDL
        /* the launcher; Play starts the game as a process of its own and the launcher quits */
        rc = launcher_gui();
#else
        printf("This build has no GUI (built without SDL3). Use: sbpc --cli help\n");
        rc = 2;
#endif
    }

    LOGI(SUB_CORE, "exit %d", rc);
    log_close();
    return rc;
}
