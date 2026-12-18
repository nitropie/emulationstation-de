//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ConfiguratorRunner.h
//
//  Shared asynchronous runner for nitropod protocol calls through Configurator::Client.
//  Requests execute on worker threads and their results are delivered by pump() on the UI
//  thread. Every request belongs to a consumer and an epoch: a result whose epoch is no longer
//  the consumer's latest epoch, or whose consumer was cancelled, is dropped without invoking
//  its callback.
//

#ifndef ES_APP_PROFILES_CONFIGURATOR_RUNNER_H
#define ES_APP_PROFILES_CONFIGURATOR_RUNNER_H

#include "profiles/ConfiguratorClient.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace Configurator
{
    enum class CallKind {
        Options,
        Presets,
        Validate,
        Repair
    };

    struct CallRequest {
        CallKind kind {CallKind::Options};
        std::string launcherPrefix;
        std::string system;
        // Present for options with a sparse preset config and for validate/repair.
        std::optional<std::string> configJson;
    };

    struct CallResult {
        CallKind kind {CallKind::Options};
        bool ok {false};
        Error error;
        std::optional<OptionsDocument> options;
        std::optional<PresetsDocument> presets;
        std::optional<ValidationResult> validation;
        std::optional<Preset> preset;
    };

    class Runner
    {
    public:
        using Consumer = std::uint64_t;
        using Epoch = std::uint64_t;
        using Callback = std::function<void(const CallResult&)>;
        // Test seam: the default executor runs Configurator::Client calls. A custom executor can
        // delay or fail calls without spawning a subprocess.
        using Executor = std::function<CallResult(const CallRequest&)>;

        struct Ticket {
            Consumer consumer {0};
            Epoch epoch {0};

            explicit operator bool() const { return consumer != 0 && epoch != 0; }
        };

        explicit Runner(Executor executor = {});
        ~Runner();
        Runner(const Runner&) = delete;
        Runner& operator=(const Runner&) = delete;

        // The shared runner pumped by the application main loop.
        static Runner& shared();

        Consumer createConsumer();
        void releaseConsumer(Consumer consumer);

        // Starts a new epoch for the consumer. Earlier requests for the consumer become stale:
        // their responses are dropped when they arrive.
        Ticket begin(Consumer consumer);
        // Queues one request under the ticket's epoch. Returns false when the ticket is no longer
        // current, the consumer is released, or the worker could not be started.
        bool submit(Ticket ticket, CallRequest request, Callback callback);
        // Drops every pending response for the consumer without releasing its id.
        void cancel(Consumer consumer);

        bool isPending(Consumer consumer) const;
        // Number of worker results waiting for pump().
        std::size_t queuedResults() const;

        // Delivers ready results whose epoch is still the latest for their consumer. Must run on
        // the UI thread. Returns the number of callbacks invoked.
        std::size_t pump();

    private:
        struct State;
        std::shared_ptr<State> mState;
        Executor mExecutor;
    };
} // namespace Configurator

#endif // ES_APP_PROFILES_CONFIGURATOR_RUNNER_H
