//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileInfoDraftTests.cpp
//

#include "TestHarness.h"

#include "profiles/ProfileInfoDraft.h"

TEST_CASE(profileInfoDraftCommitsNothingWhenUnchanged)
{
    ProfileInfoDraft draft {"David", "dog"};
    EXPECT(!draft.changed());
    draft.setDisplayName("David");
    draft.setAvatar("dog");
    EXPECT(!draft.changed());
}

TEST_CASE(profileInfoDraftTracksEachField)
{
    ProfileInfoDraft name {"David", "dog"};
    name.setDisplayName("Dora");
    EXPECT(name.changed());
    EXPECT(name.displayName() == "Dora");
    EXPECT(name.avatarId() == "dog");

    ProfileInfoDraft avatar {"David", "dog"};
    avatar.setAvatar("cat");
    EXPECT(avatar.changed());
    EXPECT(avatar.avatarId() == "cat");
    EXPECT(avatar.displayName() == "David");

    ProfileInfoDraft both {"David", "dog"};
    both.setDisplayName("Dora");
    both.setAvatar("cat");
    EXPECT(both.changed());
    EXPECT(both.displayName() == "Dora");
    EXPECT(both.avatarId() == "cat");
}

TEST_CASE(profileInfoDraftKeepsStagedValuesAfterARefusedCommit)
{
    ProfileInfoDraft draft {"David", "dog"};
    draft.setDisplayName("Dora");
    // A refusal does not call commit(), so the edit survives for the next leave.
    EXPECT(draft.changed());
    EXPECT(draft.displayName() == "Dora");
    draft.commit();
    EXPECT(!draft.changed());
    EXPECT(draft.displayName() == "Dora");
}
