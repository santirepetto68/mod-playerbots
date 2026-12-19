/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "AcceptInvitationAction.h"
#include "Config.h"
#include "Event.h"
#include "ObjectAccessor.h"
#include "PlayerbotAIConfig.h"
#include "PlayerbotSecurity.h"
#include "PlayerbotTextMgr.h"
#include "Playerbots.h"
#include "WorldPacket.h"

#include <algorithm>
#include <ctime>

// splitmix64 finalizer: a fixed integer mix, so the same input gives the same answer on every
// build and after every restart.
static uint64 MixInvitationBits(uint64 x)
{
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

// Whether a bot accepts an invitation from one inviter at a given time. Nothing is stored: the
// answer depends only on the two GUIDs and on the period the time falls in, so asking again
// within the period gives the same answer. Each bot's periods start at its own offset, so all
// bots do not change their answer at the same moment.
static bool AcceptsInvitationInPeriod(uint32 botGuid, uint32 inviterGuid, uint64 now, uint32 chance,
                                      uint64 periodSeconds)
{
    if (chance >= 100)
        return true;

    if (chance == 0)
        return false;

    uint64 const botSeed = MixInvitationBits(botGuid);
    uint64 const period = (now + botSeed % periodSeconds) / periodSeconds;
    uint64 const roll = MixInvitationBits(MixInvitationBits(botSeed ^ inviterGuid) ^ period);
    return roll % 100 < chance;
}

// Playerbots.GroupInvitationAcceptChance applies to a random bot invited by a real player whose
// account is at player level. Bots inviting bots, altbots and GM accounts are not affected.
static bool RandomBotAcceptsInvitation(Player* bot, Player* inviter)
{
    int32 const chance =
        std::clamp(sConfigMgr->GetOption<int32>("Playerbots.GroupInvitationAcceptChance", 100, false), 0, 100);
    if (chance >= 100)
        return true;

    if (!sRandomPlayerbotMgr.IsRandomBot(bot) || !IsRealPlayer(inviter))
        return true;

    if (inviter->GetSession()->GetSecurity() > SEC_PLAYER)
        return true;

    int32 const periodMinutes =
        std::max(1, sConfigMgr->GetOption<int32>("Playerbots.GroupInvitationAcceptChancePeriod", 60, false));

    return AcceptsInvitationInPeriod(bot->GetGUID().GetCounter(), inviter->GetGUID().GetCounter(),
                                     uint64(time(nullptr)), uint32(chance), uint64(periodMinutes) * 60);
}

bool AcceptInvitationAction::Execute(Event /*event*/)
{
    Group* grp = bot->GetGroupInvite();
    if (!grp)
        return false;
    Player* inviter = ObjectAccessor::FindPlayer(grp->GetLeaderGUID());
    if (!inviter)
        return false;

    if (!botAI->GetSecurity()->CheckLevelFor(PLAYERBOT_SECURITY_INVITE, false, inviter) ||
        !RandomBotAcceptsInvitation(bot, inviter))
    {
        WorldPacket data(SMSG_GROUP_DECLINE, 10);
        data << bot->GetName();
        inviter->SendDirectMessage(&data);
        bot->UninviteFromGroup();
        return false;
    }

    if (bot->isAFK() && !IsSelfBot(bot))
        bot->ToggleAFK();

    WorldPacket p;
    uint32 roles_mask = 0;
    p << roles_mask;
    bot->GetSession()->HandleGroupAcceptOpcode(p);

    if (!bot->GetGroup() || !bot->GetGroup()->IsMember(inviter->GetGUID()))
        return false;

    if (sRandomPlayerbotMgr.IsRandomBot(bot))
        botAI->SetMaster(inviter);
    // else
    // PlayerbotRepository::instance().Save(botAI);

    botAI->ResetStrategies();
    botAI->ChangeStrategy("+follow,-lfg,-bg", BOT_STATE_NON_COMBAT);
    botAI->Reset();

    botAI->TellMaster(PlayerbotTextMgr::instance().GetBotTextOrDefault("hello", "Hello", {}));

    if (sPlayerbotAIConfig.SummonWhenGroup && bot->GetDistance(inviter) > sPlayerbotAIConfig.SightDistance)
    {
        Teleport(inviter, bot, true);
    }
    return true;
}
