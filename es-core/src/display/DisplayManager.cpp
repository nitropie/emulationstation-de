//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DisplayManager.cpp
//
//  Selects the display management implementation and provides the null implementation that is
//  used on every platform without a backend, and when no session daemon socket was captured.
//

#include "display/DisplayManager.h"

#if defined(DISPLAY_MANAGER_NITROPIED)
#include "display/DisplayManagerNitropied.h"
#include "profiles/DaemonRpcSession.h"
#endif

namespace
{
    class NullDisplayManager : public DisplayManager
    {
    public:
        NullDisplayManager()
            : mSnapshot {std::make_shared<DisplaySnapshot>()}
        {
        }

        bool isAvailable() const override { return false; }
        std::shared_ptr<const DisplaySnapshot> getSnapshot() const override { return mSnapshot; }
        std::uint64_t getSequence() const override { return mSnapshot->sequence; }

        void apply(const std::string&, const std::string&) override {}
        void confirm() override {}
        void revert() override {}
        void setChangeCallback(std::function<void()>) override {}

    private:
        std::shared_ptr<const DisplaySnapshot> mSnapshot;
    };

    std::unique_ptr<DisplayManager> createDisplayManager()
    {
#if defined(DISPLAY_MANAGER_NITROPIED)
        if (!DaemonRpcSession::capture().socketPath.empty())
            return createNitropiedDisplayManager();
#endif
        return std::make_unique<NullDisplayManager>();
    }

} // namespace

std::unique_ptr<DisplayManager> createDisplayManagerForTesting() { return createDisplayManager(); }

DisplayManager& DisplayManager::getInstance()
{
    static const std::unique_ptr<DisplayManager> instance {createDisplayManager()};
    return *instance;
}
