//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ConfiguratorRunner.cpp
//

#include "profiles/ConfiguratorRunner.h"

#include "Log.h"

#include <deque>
#include <exception>
#include <map>
#include <mutex>
#include <set>
#include <system_error>
#include <thread>
#include <utility>

namespace
{
    Configurator::CallResult executeClientCall(const Configurator::CallRequest& request)
    {
        Configurator::CallResult result;
        result.kind = request.kind;
        Configurator::Client client;
        Configurator::Error error;
        switch (request.kind) {
            case Configurator::CallKind::Options: {
                Configurator::OptionsDocument document;
                const bool ok {
                    request.configJson.has_value() ?
                        client.optionsWithConfig(request.launcherPrefix, request.system,
                                                 *request.configJson, document, error) :
                        client.options(request.launcherPrefix, request.system, document, error)};
                result.ok = ok;
                result.error = error;
                if (ok)
                    result.options = std::move(document);
                return result;
            }
            case Configurator::CallKind::Presets: {
                Configurator::PresetsDocument document;
                const bool ok {
                    client.presets(request.launcherPrefix, request.system, document, error)};
                result.ok = ok;
                result.error = error;
                if (ok)
                    result.presets = std::move(document);
                return result;
            }
            case Configurator::CallKind::Validate: {
                if (!request.configJson.has_value()) {
                    result.error = Configurator::Error {Configurator::ErrorKind::InvalidRequest,
                                                        "invalid-request",
                                                        "validate needs a preset config", -1};
                    return result;
                }
                Configurator::ValidationResult validation;
                const bool ok {client.validate(request.launcherPrefix, request.system,
                                               *request.configJson, validation, error)};
                result.ok = ok;
                result.error = error;
                if (ok)
                    result.validation = std::move(validation);
                return result;
            }
            case Configurator::CallKind::Repair: {
                if (!request.configJson.has_value()) {
                    result.error =
                        Configurator::Error {Configurator::ErrorKind::InvalidRequest,
                                             "invalid-request", "repair needs a preset config", -1};
                    return result;
                }
                Configurator::Preset repaired;
                const bool ok {client.repair(request.launcherPrefix, request.system,
                                             *request.configJson, repaired, error)};
                result.ok = ok;
                result.error = error;
                if (ok)
                    result.preset = std::move(repaired);
                return result;
            }
        }
        result.error = Configurator::Error {Configurator::ErrorKind::InvalidRequest,
                                            "invalid-request", "unknown configurator call", -1};
        return result;
    }
} // namespace

namespace Configurator
{
    struct Runner::State {
        struct Completion {
            Ticket ticket;
            CallResult result;
            Callback callback;
        };

        mutable std::mutex mutex;
        std::set<Consumer> consumers;
        std::map<Consumer, Epoch> latest;
        std::map<Consumer, std::size_t> pending;
        std::deque<Completion> completions;
        Consumer nextConsumer {1};
        Epoch nextEpoch {1};
        bool stopped {false};
    };

    Runner::Runner(Executor executor)
        : mState {std::make_shared<State>()}
        , mExecutor {executor ? std::move(executor) : Executor {executeClientCall}}
    {
    }

    Runner::~Runner()
    {
        std::lock_guard<std::mutex> lock {mState->mutex};
        mState->stopped = true;
        mState->consumers.clear();
        mState->latest.clear();
        mState->pending.clear();
        mState->completions.clear();
    }

    Runner& Runner::shared()
    {
        static Runner runner;
        return runner;
    }

    Runner::Consumer Runner::createConsumer()
    {
        std::lock_guard<std::mutex> lock {mState->mutex};
        const Consumer consumer {mState->nextConsumer++};
        mState->consumers.insert(consumer);
        return consumer;
    }

    void Runner::releaseConsumer(const Consumer consumer)
    {
        std::lock_guard<std::mutex> lock {mState->mutex};
        mState->consumers.erase(consumer);
        mState->latest.erase(consumer);
        mState->pending.erase(consumer);
    }

    Runner::Ticket Runner::begin(const Consumer consumer)
    {
        std::lock_guard<std::mutex> lock {mState->mutex};
        if (mState->stopped || mState->consumers.find(consumer) == mState->consumers.end())
            return {};
        const Epoch epoch {mState->nextEpoch++};
        mState->latest[consumer] = epoch;
        mState->pending[consumer] = 0;
        return Ticket {consumer, epoch};
    }

    bool Runner::submit(const Ticket ticket, CallRequest request, Callback callback)
    {
        if (!ticket)
            return false;
        {
            std::lock_guard<std::mutex> lock {mState->mutex};
            if (mState->stopped ||
                mState->consumers.find(ticket.consumer) == mState->consumers.end()) {
                return false;
            }
            const auto latest {mState->latest.find(ticket.consumer)};
            if (latest == mState->latest.end() || latest->second != ticket.epoch)
                return false;
            ++mState->pending[ticket.consumer];
        }

        const std::shared_ptr<State> state {mState};
        const Executor executor {mExecutor};
        try {
            std::thread([state, executor, ticket, request = std::move(request),
                         callback = std::move(callback)]() mutable {
                CallResult result;
                try {
                    result = executor(request);
                }
                catch (const std::exception& error) {
                    result.kind = request.kind;
                    result.ok = false;
                    result.error =
                        Error {ErrorKind::ProcessFailed, "worker-failed",
                               std::string {"the configurator call failed: "} + error.what(), -1};
                }
                catch (...) {
                    result.kind = request.kind;
                    result.ok = false;
                    result.error = Error {ErrorKind::ProcessFailed, "worker-failed",
                                          "the configurator call failed", -1};
                }
                {
                    std::lock_guard<std::mutex> lock {state->mutex};
                    if (!state->stopped) {
                        state->completions.push_back(
                            State::Completion {ticket, std::move(result), std::move(callback)});
                    }
                }
            }).detach();
        }
        catch (const std::system_error& error) {
            std::lock_guard<std::mutex> lock {mState->mutex};
            const auto pending {mState->pending.find(ticket.consumer)};
            if (pending != mState->pending.end() && pending->second > 0)
                --pending->second;
            LOG(LogWarning) << "Could not start a configurator worker: " << error.what();
            return false;
        }
        return true;
    }

    void Runner::cancel(const Consumer consumer)
    {
        std::lock_guard<std::mutex> lock {mState->mutex};
        mState->latest.erase(consumer);
        mState->pending.erase(consumer);
    }

    bool Runner::isPending(const Consumer consumer) const
    {
        std::lock_guard<std::mutex> lock {mState->mutex};
        const auto pending {mState->pending.find(consumer)};
        return pending != mState->pending.end() && pending->second > 0;
    }

    std::size_t Runner::queuedResults() const
    {
        std::lock_guard<std::mutex> lock {mState->mutex};
        return mState->completions.size();
    }

    std::size_t Runner::pump()
    {
        std::deque<State::Completion> ready;
        {
            std::lock_guard<std::mutex> lock {mState->mutex};
            if (mState->stopped)
                return 0;
            ready.swap(mState->completions);
        }

        std::size_t delivered {0};
        for (State::Completion& completion : ready) {
            bool current {false};
            {
                std::lock_guard<std::mutex> lock {mState->mutex};
                if (!mState->stopped &&
                    mState->consumers.find(completion.ticket.consumer) != mState->consumers.end()) {
                    const auto latest {mState->latest.find(completion.ticket.consumer)};
                    if (latest != mState->latest.end() &&
                        latest->second == completion.ticket.epoch) {
                        current = true;
                        const auto pending {mState->pending.find(completion.ticket.consumer)};
                        if (pending != mState->pending.end() && pending->second > 0)
                            --pending->second;
                    }
                }
            }
            if (current && completion.callback) {
                completion.callback(completion.result);
                ++delivered;
            }
        }
        return delivered;
    }
} // namespace Configurator
