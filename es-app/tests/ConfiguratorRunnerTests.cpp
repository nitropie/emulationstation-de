//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ConfiguratorRunnerTests.cpp
//
//  Test cases for the asynchronous configurator runner: UI-thread delivery, stale-epoch
//  dropping, cancellation, named error and timeout delivery, and the default client executor.
//

#include "TestHarness.h"

#include "profiles/ConfiguratorRunner.h"

#include "LaunchPresetTestSupport.h"

#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>

namespace
{
    using namespace std::chrono_literals;

    Configurator::CallResult validationResult(const std::string& label)
    {
        Configurator::CallResult result;
        result.kind = Configurator::CallKind::Validate;
        result.ok = true;
        Configurator::ValidationResult validation;
        validation.system = label;
        validation.status = Configurator::Classification::Compatible;
        result.validation = std::move(validation);
        return result;
    }

    bool waitFor(const std::function<bool()>& predicate)
    {
        const auto deadline {std::chrono::steady_clock::now() + 3000ms};
        while (!predicate()) {
            if (std::chrono::steady_clock::now() >= deadline)
                return false;
            std::this_thread::sleep_for(1ms);
        }
        return true;
    }

    class GatedExecutor
    {
    public:
        Configurator::CallResult operator()(const Configurator::CallRequest& request)
        {
            {
                std::unique_lock<std::mutex> lock {mMutex};
                mThreads.insert({request.system, std::this_thread::get_id()});
                mStarted.insert(request.system);
                mCondition.notify_all();
                mCondition.wait(lock, [this, &request] {
                    return mReleased.find(request.system) != mReleased.end();
                });
            }
            if (request.system == "error")
                return errorResult("error");
            if (request.system == "timeout")
                return timeoutResult("timeout");
            return validationResult(request.system);
        }

        void waitStarted(const std::string& key)
        {
            std::unique_lock<std::mutex> lock {mMutex};
            mCondition.wait(lock, [this, &key] { return mStarted.find(key) != mStarted.end(); });
        }

        void release(const std::string& key)
        {
            std::lock_guard<std::mutex> lock {mMutex};
            mReleased.insert(key);
            mCondition.notify_all();
        }

        std::thread::id threadFor(const std::string& key)
        {
            std::lock_guard<std::mutex> lock {mMutex};
            const auto found {mThreads.find(key)};
            return found == mThreads.end() ? std::thread::id {} : found->second;
        }

        static Configurator::CallResult errorResult(const std::string& label)
        {
            Configurator::CallResult result;
            result.kind = Configurator::CallKind::Validate;
            result.ok = false;
            result.error = Configurator::Error {Configurator::ErrorKind::ConfigError,
                                                "config_error", "bad " + label, 78};
            return result;
        }

        static Configurator::CallResult timeoutResult(const std::string& label)
        {
            Configurator::CallResult result;
            result.kind = Configurator::CallKind::Validate;
            result.ok = false;
            result.error = Configurator::Error {Configurator::ErrorKind::Timeout, "timeout",
                                                "timed out " + label, -1};
            return result;
        }

    private:
        std::mutex mMutex;
        std::condition_variable mCondition;
        std::set<std::string> mStarted;
        std::set<std::string> mReleased;
        std::map<std::string, std::thread::id> mThreads;
    };

    Configurator::CallRequest validateRequest(const std::string& key)
    {
        Configurator::CallRequest request;
        request.kind = Configurator::CallKind::Validate;
        request.launcherPrefix = "fake-launcher";
        request.system = key;
        request.configJson = "preset-" + key;
        return request;
    }
} // namespace

TEST_CASE(configuratorRunnerDropsStaleEpochAndDeliversOnCallerThread)
{
    GatedExecutor executor;
    Configurator::Runner runner {
        [&executor](const Configurator::CallRequest& request) { return executor(request); }};
    const auto callerThread {std::this_thread::get_id()};
    const Configurator::Runner::Consumer consumer {runner.createConsumer()};
    Configurator::Runner::Ticket oldTicket {runner.begin(consumer)};
    std::string delivered;
    int oldCallbacks {0};
    int newCallbacks {0};
    std::thread::id callbackThread {};
    EXPECT(runner.submit(oldTicket, validateRequest("old"),
                         [&](const Configurator::CallResult& result) {
                             ++oldCallbacks;
                             delivered = result.validation ? result.validation->system : "none";
                         }));
    executor.waitStarted("old");
    EXPECT(executor.threadFor("old") != callerThread);

    Configurator::Runner::Ticket newTicket {runner.begin(consumer)};
    EXPECT(runner.submit(newTicket, validateRequest("new"),
                         [&](const Configurator::CallResult& result) {
                             ++newCallbacks;
                             callbackThread = std::this_thread::get_id();
                             delivered = result.validation ? result.validation->system : "none";
                         }));
    executor.waitStarted("new");
    EXPECT(runner.isPending(consumer));
    executor.release("new");
    EXPECT(waitFor([&] {
        runner.pump();
        return newCallbacks == 1;
    }));
    EXPECT(newCallbacks == 1);
    EXPECT(oldCallbacks == 0);
    EXPECT(delivered == "new");
    EXPECT(callbackThread == callerThread);
    EXPECT(!runner.isPending(consumer));

    executor.release("old");
    EXPECT(waitFor([&] { return runner.queuedResults() >= 1; }));
    EXPECT(runner.pump() == 0);
    EXPECT(oldCallbacks == 0);
    EXPECT(delivered == "new");

    runner.releaseConsumer(consumer);
    EXPECT(!runner.submit(newTicket, validateRequest("after-release"), nullptr));
}

TEST_CASE(configuratorRunnerCancellationDropsPendingResponse)
{
    GatedExecutor executor;
    Configurator::Runner runner {
        [&executor](const Configurator::CallRequest& request) { return executor(request); }};
    const Configurator::Runner::Consumer consumer {runner.createConsumer()};
    const Configurator::Runner::Ticket ticket {runner.begin(consumer)};
    int callbacks {0};
    EXPECT(runner.submit(ticket, validateRequest("cancel"),
                         [&](const Configurator::CallResult&) { ++callbacks; }));
    executor.waitStarted("cancel");
    EXPECT(runner.isPending(consumer));
    runner.cancel(consumer);
    EXPECT(!runner.isPending(consumer));
    EXPECT(!runner.submit(ticket, validateRequest("late"),
                          [&](const Configurator::CallResult&) { ++callbacks; }));
    executor.release("cancel");
    EXPECT(waitFor([&] { return runner.queuedResults() >= 1; }));
    EXPECT(runner.pump() == 0);
    EXPECT(callbacks == 0);
}

TEST_CASE(configuratorRunnerDeliversNamedErrorAndTimeoutOnUiThread)
{
    GatedExecutor executor;
    Configurator::Runner runner {
        [&executor](const Configurator::CallRequest& request) { return executor(request); }};
    const auto callerThread {std::this_thread::get_id()};
    const Configurator::Runner::Consumer consumer {runner.createConsumer()};
    const Configurator::Runner::Ticket ticket {runner.begin(consumer)};
    int callbacks {0};
    Configurator::CallResult errorResult;
    Configurator::CallResult timeoutResult;
    std::thread::id errorThread {};
    std::thread::id timeoutThread {};

    executor.release("error");
    EXPECT(runner.submit(ticket, validateRequest("error"),
                         [&](const Configurator::CallResult& result) {
                             ++callbacks;
                             errorThread = std::this_thread::get_id();
                             errorResult = result;
                         }));
    EXPECT(waitFor([&] {
        runner.pump();
        return callbacks == 1;
    }));
    EXPECT(errorThread == callerThread);
    EXPECT(!errorResult.ok);
    EXPECT(errorResult.error.kind == Configurator::ErrorKind::ConfigError);
    EXPECT(errorResult.error.name() == "config-error");
    EXPECT(errorResult.error.code == "config_error");
    EXPECT(errorResult.error.exitCode == 78);
    EXPECT(errorResult.error.message == "bad error");

    executor.release("timeout");
    EXPECT(runner.submit(ticket, validateRequest("timeout"),
                         [&](const Configurator::CallResult& result) {
                             ++callbacks;
                             timeoutThread = std::this_thread::get_id();
                             timeoutResult = result;
                         }));
    EXPECT(waitFor([&] {
        runner.pump();
        return callbacks == 2;
    }));
    EXPECT(timeoutThread == callerThread);
    EXPECT(!timeoutResult.ok);
    EXPECT(timeoutResult.error.kind == Configurator::ErrorKind::Timeout);
    EXPECT(std::string {timeoutResult.error.name()} == "timeout");
    EXPECT(timeoutResult.error.message == "timed out timeout");
    EXPECT(timeoutResult.error.describe().find("timeout") != std::string::npos);
}

#if !defined(_WIN64)
TEST_CASE(configuratorRunnerDefaultExecutorUsesProtocolV2Client)
{
    Configurator::Runner runner;
    const Configurator::Runner::Consumer consumer {runner.createConsumer()};
    const Configurator::Runner::Ticket ticket {runner.begin(consumer)};
    const std::string prefix {LaunchPresetTestSupport::scriptPrefix()};
    Configurator::CallResult presetsResult;
    Configurator::CallResult optionsResult;
    Configurator::CallResult validateResult;
    Configurator::CallResult repairResult;
    int callbacks {0};
    const auto delivery = [&](Configurator::CallResult& target) {
        return [&targets = target, &callbacks](const Configurator::CallResult& result) {
            targets = result;
            ++callbacks;
        };
    };
    Configurator::CallRequest presets;
    presets.kind = Configurator::CallKind::Presets;
    presets.launcherPrefix = prefix;
    presets.system = "nes";
    EXPECT(runner.submit(ticket, presets, delivery(presetsResult)));
    EXPECT(waitFor([&] {
        runner.pump();
        return callbacks == 1;
    }));
    EXPECT(presetsResult.ok && presetsResult.presets.has_value());
    if (presetsResult.presets.has_value())
        EXPECT(presetsResult.presets->presets.size() == 4);

    Configurator::CallRequest options;
    options.kind = Configurator::CallKind::Options;
    options.launcherPrefix = prefix;
    options.system = "nes";
    options.configJson = LaunchPresetTestSupport::presetJson("nes", "ok", "compatible");
    EXPECT(runner.submit(ticket, options, delivery(optionsResult)));
    EXPECT(waitFor([&] {
        runner.pump();
        return callbacks == 2;
    }));
    EXPECT(optionsResult.ok && optionsResult.options.has_value());

    Configurator::CallRequest validate;
    validate.kind = Configurator::CallKind::Validate;
    validate.launcherPrefix = prefix;
    validate.system = "nes";
    validate.configJson = LaunchPresetTestSupport::presetJson("nes", "ok", "compatible");
    EXPECT(runner.submit(ticket, validate, delivery(validateResult)));
    EXPECT(waitFor([&] {
        runner.pump();
        return callbacks == 3;
    }));
    EXPECT(validateResult.ok && validateResult.validation.has_value());

    Configurator::CallRequest repair;
    repair.kind = Configurator::CallKind::Repair;
    repair.launcherPrefix = prefix;
    repair.system = "nes";
    repair.configJson =
        R"({"schema":"nitropod.preset","version":1,"uuid":"p1","name":"Broken","origin":"user","template":"nes-retroarch","selection":{"removed.flag":"removed","core":"old"}})";
    EXPECT(runner.submit(ticket, repair, delivery(repairResult)));
    EXPECT(waitFor([&] {
        runner.pump();
        return callbacks == 4;
    }));
    EXPECT(repairResult.ok && repairResult.preset.has_value());
    if (repairResult.preset.has_value()) {
        const auto core {repairResult.preset->selection.find("core")};
        EXPECT(core != repairResult.preset->selection.end() && core->second == "fceumm");
    }
}
#endif
