// Armour and kit refunds: the old armour and helmet go back, the right money
// is paid, and an old purchase never becomes refundable again. Runs the GC's
// own refund_purchases.inc and refund_take_back.inc over a made up player.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#include "refund_sdk.h"
using namespace RefundSdk;

namespace Platform { void Print(const char *, ...) {} }
int s_failed;
#define CHECK(what) do { if (!(what)) { s_failed++; printf("FAILED line %d: %s\n", __LINE__, #what); } } while (0)

#include "offsets.inc" // struct Offsets, from refund_game_state.inc
Offsets s_off;

struct Player
{
    uint8_t life = 0, inBuyZone = 1, helmet = 0, heavy = 0, kit = 0;
    int armour = 0, money = 16000;
    int bought[64] = {};
    uint32_t guns[4] = { InvalidEHandleIndex, InvalidEHandleIndex, InvalidEHandleIndex, InvalidEHandleIndex };
};
Player s_player;
edict_t s_list[MaxEdicts];
edict_t *s_edictList = s_list;
int s_round = 3;
bool s_suppressUserMessages;
void *s_maxMoneyConVar, *s_serverGameClients;
void(REFUND_CALL *s_ogClientCommand)(REFUND_THIS, edict_t *, const CCommand &);

template<typename T> T ReadField(const void *base, int offset) { T v; memcpy(&v, static_cast<const uint8_t *>(base) + offset, sizeof(T)); return v; }
template<typename T> void WriteField(void *base, int offset, T v) { memcpy(static_cast<uint8_t *>(base) + offset, &v, sizeof(T)); }
void *EdictToBaseEntity(edict_t *e) { return e && !e->IsFree() && e->IsFull() ? e->m_pUnk : nullptr; }
edict_t *BaseEntityToEdict(void *) { return s_list + 1; }
void FreeContainingEntity(edict_t *) {}
edict_t *EdictFromHandle(uint32_t) { return nullptr; }
bool ToolsGetKeyValue(void *, const char *, char *, int) { return false; }
float ConVarFloat(void *) { return 16000.0f; }
int CurrentRound() { return s_round; }
bool InBuyPeriod() { return true; }
void PrintToPlayer(edict_t *, const char *, ...) {}
bool EnsureUserMessageHook(edict_t *) { return true; }

#include "purchases.inc"
#include "take_back.inc"

#ifdef OLD_CODE
void ForgetSpentEquipment(void *, std::vector<Purchase> &) {}
void ForgetLostPurchases() {}
void ForgetPlayerPurchases(int) {}
#define REFUNDABLE(p) EquipmentRefundable(&s_player, p)
#else
#define REFUNDABLE(p) EquipmentRefundable(&s_player, p, s_purchases[1])
#endif

enum { Kevlar = 26, Suit = 27, Kit = 28, Heavy = 29 }; // buy menu places

void Frame() { ForgetLostPurchases(); }

// the game's own buy, with ours around it as Hk_ClientCommand has it
bool Buy(int what)
{
    Player &p = s_player;
    DropStalePurchases();
    ForgetSpentEquipment(&p, s_purchases[1]);
    const Equipment before = ReadEquipment(&p);
    const int money = p.money;
    if (what == Kevlar && p.armour < 100) { p.money -= 650; p.armour = 100; p.bought[50]++; }
    else if (what == Suit && p.armour >= 100 && !p.helmet) { p.money -= 350; p.helmet = 1; p.bought[51]++; }
    else if (what == Suit && p.armour < 100) { p.money -= p.helmet ? 650 : 1000; p.armour = 100; p.helmet = 1; p.bought[51]++; }
    else if (what == Kit && !p.kit) { p.money -= 400; p.kit = 1; p.bought[55]++; }
    else if (what == Heavy && !p.heavy) { p.money -= 6000; p.armour = 200; p.helmet = 1; p.heavy = 1; p.bought[52]++; }
    else return false;
    const bool tracked = RecordEquipmentPurchase(s_list + 1, &p, money - p.money, what, before);
    Frame();
    return tracked;
}
bool Refund(int what) { const bool ok = TryRefund(s_list + 1, "", what); Frame(); return ok; }
// how many REFUND buttons the buy menu shows
int Buttons()
{
    int n = 0;
    for (const Purchase &purchase : s_purchases[1]) n += purchase.round == s_round && REFUNDABLE(purchase) ? 1 : 0;
    return n;
}
void Start(int armour, int helmet)
{
    s_purchases.clear();
    s_player = Player{};
    s_player.armour = armour;
    s_player.helmet = static_cast<uint8_t>(helmet);
    s_round++;
}
bool Is(int armour, int helmet, int money) { return s_player.armour == armour && s_player.helmet == helmet && s_player.money == money; }
// the event the game sends when somebody is put back on their feet
void Spawned() { ForgetPlayerPurchases(1); }

int main()
{
    s_off.inBuyZone = offsetof(Player, inBuyZone); s_off.lifeState = offsetof(Player, life); s_off.account = offsetof(Player, money);
    s_off.armorValue = offsetof(Player, armour); s_off.hasHelmet = offsetof(Player, helmet);
    s_off.hasHeavyArmor = offsetof(Player, heavy); s_off.hasDefuser = offsetof(Player, kit);
    s_off.purchasesThisRound = offsetof(Player, bought); s_off.purchasesCount = 64;
    s_off.myWeapons = offsetof(Player, guns); s_off.myWeaponsCount = 4;
    s_list[1].m_fStateFlags = FlEdictFull;
    s_list[1].m_pUnk = &s_player;

    // 40 left from last round: every road back to 40
    for (int helmet = 0; helmet <= 1; helmet++)
    {
        Start(40, helmet);
        CHECK(Buy(Kevlar) && Buttons() == 1 && Refund(Kevlar) && Is(40, helmet, 16000) && s_player.bought[50] == 0);
        Start(40, helmet);
        CHECK(Buy(Suit) && s_player.money == (helmet ? 15350 : 15000) && Refund(Suit) && Is(40, helmet, 16000));
        CHECK(s_player.bought[51] == 0 && !Refund(Suit) && Is(40, helmet, 16000));
    }
    Start(0, 0);
    CHECK(Buy(Suit) && Refund(Suit) && Is(0, 0, 16000));

    // 100 with no helmet, the helmet for 350
    Start(100, 0);
    CHECK(Buy(Suit) && Is(100, 1, 15650) && Refund(Suit) && Is(100, 0, 16000));

    // kevlar, then the helmet: either order asked for, or one only
    for (int armour : { 0, 40 })
    {
        Start(armour, 0);
        CHECK(Buy(Kevlar) && Buy(Suit) && Is(100, 1, 15000) && Buttons() == 1);
        CHECK(Refund(Suit) && Is(100, 0, 15350) && Buttons() == 1); // only that one: fine as it is
        CHECK(Refund(Kevlar) && Is(armour, 0, 16000));

        Start(armour, 0);
        Buy(Kevlar); Buy(Suit);
        Refund(Kevlar); // the helmet has to go back first
        CHECK(Is(100, 1, 15000));
        CHECK(!(s_player.helmet && s_player.armour == armour));
        Refund(Suit); Refund(Kevlar);
        CHECK(Is(armour, 0, 16000));
    }
    Start(40, 0);
    CHECK(Buy(Kevlar) && Buy(Suit) && Buy(Heavy) && Buttons() == 1 && !Refund(Kevlar) && !Refund(Suit));
    CHECK(Refund(Heavy) && Is(100, 1, 15000) && !s_player.heavy && Refund(Suit) && Refund(Kevlar) && Is(40, 0, 16000));

    // shot after buying
    Start(40, 0);
    Buy(Suit);
    s_player.armour = 73; Frame();
    CHECK(Buttons() == 0 && !Refund(Suit) && Is(73, 1, 15000));
    // back at 100 by itself (warmup, a mode that gives armour)
    s_player.armour = 100; Frame();
    CHECK(Buttons() == 0 && !Refund(Suit) && Is(100, 1, 15000));

    // shot, bought again, that one refunded: back to 73, and the first stays spent
    Start(0, 0);
    Buy(Kevlar);
    s_player.armour = 73; Frame();
    CHECK(Buy(Kevlar) && Buttons() == 1 && Refund(Kevlar) && Is(73, 0, 15350));
    s_player.armour = 100; Frame();
    CHECK(!Refund(Kevlar) && Is(100, 0, 15350));
    // the same with the shot and the buy inside one frame
    Start(0, 0);
    Buy(Kevlar);
    s_player.armour = 73;
    CHECK(Buy(Kevlar) && Refund(Kevlar) && Is(73, 0, 15350));
    s_player.armour = 100;
    CHECK(!Refund(Kevlar) && Is(100, 0, 15350));

    // the kit: gone and another picked up is not the one that was bought
    Start(0, 0);
    CHECK(Buy(Kit) && Refund(Kit) && !s_player.kit && s_player.money == 16000 && s_player.bought[55] == 0);
    Buy(Kit);
    s_player.kit = 0; Frame(); s_player.kit = 1; Frame();
    CHECK(!Refund(Kit) && s_player.money == 15600);
    // a shot does not cost the kit its refund
    Start(0, 0);
    Buy(Kit); Buy(Kevlar);
    s_player.armour = 50; Frame();
    CHECK(Refund(Kit) && !Refund(Kevlar));

    // dead, then back in the same round with armour 100 and a kit
    Start(0, 0);
    Buy(Suit); Buy(Kit);
    s_player.life = 2; Frame(); s_player.life = 0; Frame();
    CHECK(Buttons() == 0 && !Refund(Suit) && !Refund(Kit) && Is(100, 1, 14600));

    // warmup into the match: the round number stays, they are only spawned again
    Start(0, 0);
    Buy(Suit); Buy(Kit);
    Spawned();
    CHECK(Buttons() == 0 && !Refund(Suit) && !Refund(Kit));

    // the next round, and the other side after half time
    Start(0, 0);
    Buy(Suit);
    s_round++;
    CHECK(Buttons() == 0 && !Refund(Suit) && Is(100, 1, 15000));

    // they leave, and somebody else gets their place
    Start(0, 0);
    Buy(Suit);
    s_list[1].m_fStateFlags = FlEdictFree; Frame(); s_list[1].m_fStateFlags = FlEdictFull;
    CHECK(Buttons() == 0 && !Refund(Suit));

    printf(s_failed ? "%d checks FAILED\n" : "armour refund tests: all passed\n", s_failed);
    return s_failed != 0;
}
