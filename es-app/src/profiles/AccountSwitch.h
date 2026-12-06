//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  AccountSwitch.h
//
//  The ACCOUNTS switch commit contract: a switch shows the requested state only
//  after the supervisor accepted it. On refusal it returns to the last committed
//  state, so an optimistic toggle cannot survive a rejected request.
//

#ifndef ES_APP_PROFILES_ACCOUNT_SWITCH_H
#define ES_APP_PROFILES_ACCOUNT_SWITCH_H

namespace AccountSwitch
{
    // `requested` is the state the user just asked for; `published` is whether the
    // supervisor accepted the request; `committed` is the state before the attempt.
    inline bool settled(const bool requested, const bool published, const bool committed)
    {
        return published ? requested : committed;
    }
} // namespace AccountSwitch

#endif // ES_APP_PROFILES_ACCOUNT_SWITCH_H
