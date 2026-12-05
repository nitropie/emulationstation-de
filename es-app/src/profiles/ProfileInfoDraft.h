//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileInfoDraft.h
//
//  The staged display-name/avatar edit behind PROFILE INFO. Pure: the screen
//  stages values, the draft decides whether a commit is needed, and a failed
//  commit leaves the staged values in place so a later leave can retry.
//

#ifndef ES_APP_PROFILES_PROFILE_INFO_DRAFT_H
#define ES_APP_PROFILES_PROFILE_INFO_DRAFT_H

#include <string>

class ProfileInfoDraft
{
public:
    ProfileInfoDraft(std::string displayName, std::string avatarId);

    void setDisplayName(const std::string& displayName);
    void setAvatar(const std::string& avatarId);

    const std::string& displayName() const { return mDisplayName; }
    const std::string& avatarId() const { return mAvatarId; }

    // True when either staged value differs from the committed one.
    bool changed() const;

    // Marks the staged values as committed after a successful RPC.
    void commit();

private:
    std::string mCommittedName;
    std::string mCommittedAvatar;
    std::string mDisplayName;
    std::string mAvatarId;
};

#endif // ES_APP_PROFILES_PROFILE_INFO_DRAFT_H
