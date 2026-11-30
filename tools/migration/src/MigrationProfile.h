//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  MigrationProfile.h
//
//  The per-profile Phase 1 -> profile.db migration (zp2.4a), and the profile settings bundle
//  validator. Staging only: every write happens below the inherited staging descriptor.
//

#ifndef ES_TOOLS_MIGRATION_PROFILE_H
#define ES_TOOLS_MIGRATION_PROFILE_H

#include <functional>
#include <string>

namespace MigrationProfile
{
    // Test seams. All are no-ops in production.
    struct Hooks {
        // Runs just before the profile.db pre-create; a test can make the pre-create fail.
        std::function<void(int)> beforePreCreate;
        // Runs immediately after the profile.db pre-create and before SQLite opens it. The
        // staging fd is passed so a test can replace the file and exercise the inode guard.
        std::function<void(int)> afterPreCreate;
        // Runs after profile.db was pre-created; returning true simulates a build failure.
        std::function<bool()> failBuild;
        // Runs after the build, before the checkpoint; returning true simulates a checkpoint
        // failure. The build is still committed.
        std::function<bool()> failCheckpoint;
        // Runs after the read-write connection is closed; returning true simulates a sidecar
        // left behind.
        std::function<bool()> leaveSidecar;
        // Runs after the verification; returning true forces a verification failure.
        std::function<bool()> failVerify;
        // Ordering log: receives "report-fsync" and "dir-fsync" in the durability sequence.
        std::function<void(const char*)> orderLog;
        // Instrumented path trace for the switched-cwd window. Every traced path-taking syscall
        // reports (operation, dirfd, path) before the call. Empty in main; no behaviour effect.
        std::function<void(const char*, int, const char*)> pathCall;
        // Called immediately after the working directory is switched to staging, with the path
        // getcwd() reports there.
        std::function<void(const std::string&)> afterCwdSwitch;
    };

    // profile-db. Linux only; returns 2 with "unsupported platform" elsewhere.
    int runProfileDb(int stagingFd, const std::string& requestName, const Hooks& hooks = {});

    // validate-bundle. An empty catalog path skips the catalog cross-check.
    int runValidateBundle(const std::string& bundlePath, const std::string& catalogPath);

    // The full help text, including both exit tables. Static storage.
    const char* helpText();

    // True when this build can run profile-db.
    bool platformSupported();
} // namespace MigrationProfile

#endif // ES_TOOLS_MIGRATION_PROFILE_H
