//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DisplayManager.h
//
//  Display output and mode management interface.
//
//  The implementation is selected at build time and hides the platform details behind an
//  asynchronous action API: actions return immediately and the resulting state is published as an
//  immutable snapshot that the UI and renderer read.
//

#ifndef ES_CORE_DISPLAY_MANAGER_H
#define ES_CORE_DISPLAY_MANAGER_H

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct DisplayMode {
    std::string id;
    int width {0};
    int height {0};
    int refreshHz {0};
    int refreshMilliHz {0};
    bool interlaced {false};
};

struct DisplayOutput {
    std::string name;
    std::string card;
    bool connected {false};
    std::optional<int> index;
    std::optional<DisplayMode> preferred;
    std::vector<DisplayMode> modes;
};

struct DisplayCap {
    int width {0};
    int height {0};
};

struct DisplayStoredSelection {
    std::string output;
    std::string mode;
    std::string updatedBy;
    std::string updatedAt;
};

struct DisplayPendingChange {
    std::string output;
    std::string mode;
    std::uint64_t remainingMs {0};
};

struct DisplayOutputRef {
    std::string name;
    std::string card;
    int index {0};
};

struct DisplayDevice {
    DisplayOutputRef output;
    DisplayMode mode;
    std::vector<DisplayMode> validModes;
};

struct DisplaySnapshot {
    bool available {false};
    std::vector<DisplayOutput> outputs;
    std::optional<DisplayCap> cap;
    bool capIgnored {false};
    std::optional<std::string> defaultMode;
    std::optional<DisplayStoredSelection> stored;
    std::optional<DisplayPendingChange> pending;
    std::optional<DisplayDevice> device;
    std::optional<std::string> problem;
    // The last failure reported by the backend or by a refused command. Empty when there is none.
    std::string lastError;
    // Increases every time a new failure is published, even when its text repeats.
    std::uint64_t errorSequence {0};
    // Increases every time a snapshot is published.
    std::uint64_t sequence {0};
};

class DisplayManager
{
public:
    virtual ~DisplayManager() = default;

    static DisplayManager& getInstance();

    DisplayManager(const DisplayManager&) = delete;
    DisplayManager& operator=(const DisplayManager&) = delete;

    static constexpr bool hasBackend()
    {
#if defined(DISPLAY_MANAGER_NITROPIED)
        return true;
#else
        return false;
#endif
    }

    // False in builds without a backend and, with a backend, while the daemon status stream is not
    // available. The null implementation always reports false so no display menu is offered.
    virtual bool isAvailable() const = 0;

    // The current state. The pointer stays valid when a newer snapshot is published, so the UI can
    // hold on to it while it draws a frame.
    virtual std::shared_ptr<const DisplaySnapshot> getSnapshot() const = 0;

    // The sequence number of the current snapshot, a cheap way to detect that it changed.
    virtual std::uint64_t getSequence() const = 0;

    // The actions below return immediately. Their progress and outcome are published through the
    // snapshot, including server-side expiry of a pending change.
    virtual void apply(const std::string& output, const std::string& mode) = 0;
    virtual void confirm() = 0;
    virtual void revert() = 0;

    // Set by the UI integration to notice every published snapshot, including server-side expiry
    // events. The callback runs on the backend worker thread and must not touch the GUI directly.
    virtual void setChangeCallback(std::function<void()> callback) = 0;

protected:
    DisplayManager() = default;
};

// Test seam: the same backend selection as getInstance(), without the process-wide singleton, so a
// test can cover the null backend and the thin client side by side. The frontend never calls this.
std::unique_ptr<DisplayManager> createDisplayManagerForTesting();

#endif // ES_CORE_DISPLAY_MANAGER_H
