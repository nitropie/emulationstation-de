//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileInfoDraft.cpp
//

#include "profiles/ProfileInfoDraft.h"

#include <utility>

ProfileInfoDraft::ProfileInfoDraft(std::string displayName, std::string avatarId)
    : mCommittedName {std::move(displayName)}
    , mCommittedAvatar {std::move(avatarId)}
    , mDisplayName {mCommittedName}
    , mAvatarId {mCommittedAvatar}
{
}

void ProfileInfoDraft::setDisplayName(const std::string& displayName)
{
    mDisplayName = displayName;
}

void ProfileInfoDraft::setAvatar(const std::string& avatarId)
{
    mAvatarId = avatarId;
}

bool ProfileInfoDraft::changed() const
{
    return mDisplayName != mCommittedName || mAvatarId != mCommittedAvatar;
}

void ProfileInfoDraft::commit()
{
    mCommittedName = mDisplayName;
    mCommittedAvatar = mAvatarId;
}
