#pragma once

// The desktop runner owns one anonymous input pipe per RAD process.
// Only the device worker reads it, between completed batches. Never suspend
// a thread that may hold a Vulkan fence or a worker-pool lock.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#else
#include <poll.h>
#include <unistd.h>
#include <cerrno>
#endif

inline bool GuiPauseEnabled ()
{
    static const bool enabled = [] {
        const char *value = std::getenv ("RESDHLT_GUI_PAUSE");
        return value && !std::strcmp (value, "1");
    } ();
    return enabled;
}

inline void GuiPauseNotify (const char *event)
{
    std::fprintf (stderr, "[ReSDHLT] %s\n", event);
    std::fflush (stderr);
}

struct GuiPauseScope
{
    GuiPauseScope () { if (GuiPauseEnabled ()) GuiPauseNotify ("ready"); }
    ~GuiPauseScope () { if (GuiPauseEnabled ()) GuiPauseNotify ("done"); }
};

inline bool GuiPauseRead (bool blocking, char &command)
{
#ifdef _WIN32
    HANDLE input = GetStdHandle (STD_INPUT_HANDLE);
    DWORD count = 0;
    if (!blocking && (!PeekNamedPipe (input, nullptr, 0, nullptr, &count, nullptr) || !count))
        return false;
    return ReadFile (input, &command, 1, &count, nullptr) && count == 1;
#else
    struct pollfd input = {STDIN_FILENO, POLLIN, 0};
    if (!blocking && (poll (&input, 1, 0) <= 0 || !(input.revents & POLLIN)))
        return false;
    ssize_t count;
    do { count = read (STDIN_FILENO, &command, 1); } while (count < 0 && errno == EINTR);
    return count == 1;
#endif
}

inline void GuiPauseCheckpoint ()
{
    if (!GuiPauseEnabled ()) return;
    char command;
    if (!GuiPauseRead (false, command) || command != 'P') return;
    GuiPauseNotify ("paused");
    // Losing the parent closes the pipe. Never leave an orphan waiting.
    while (GuiPauseRead (true, command) && command != 'R') {}
    GuiPauseNotify ("resumed");
}
