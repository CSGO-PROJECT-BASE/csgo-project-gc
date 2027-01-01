// Tests for gc_link_rules.h (22 Dec 2026): the GC's link with the match
// server is not left open after the player leaves.
// Build: g++ -std=c++17 -I.. gc_link_rules_tests.cpp (or cl /EHsc /I..)
#include "gc_link_rules.h"
#include <cstdio>
#include <set>

static int s_failed, s_passed;

static void Check(bool ok, const char *what)
{
    if (ok)
    {
        s_passed++;
    }
    else
    {
        s_failed++;
        std::printf("FAIL: %s\n", what);
    }
}

// The client's side as networking_client.cpp keeps it, with the rules applied.
struct Client
{
    bool tidy = true;
    unsigned tickets = 0;
    std::set<unsigned long long> accepted;
    std::set<unsigned long long> open; // links open on our side
    int closedByUs = 0;

    void Request(unsigned long long server, bool gameServer = true)
    {
        switch (GcLinkRules::OnRequest(gameServer, tidy, tickets))
        {
        case GcLinkRules::Request::Accept:
            open.insert(server);
            accepted.insert(server);
            break;
        case GcLinkRules::Request::TurnDown:
            open.erase(server);
            break;
        case GcLinkRules::Request::Ignore:
            break;
        }
    }
    void Cancel(unsigned long long ticketServer)
    {
        if (ticketServer)
        {
            open.erase(ticketServer); // the channel close that was always there
        }
        tickets--;
        if (GcLinkRules::CloseAllAfterCancel(tidy, tickets, static_cast<unsigned>(accepted.size())))
        {
            for (unsigned long long s : accepted)
            {
                closedByUs += open.erase(s) ? 1 : 0;
            }
            accepted.clear();
        }
    }
};

int main()
{
    const unsigned long long server = 90000000000001ull, other = 90000000000002ull;

    // A normal match: ticket, link, kick.
    {
        Client c;
        c.tickets = 1;
        c.Request(server);
        Check(c.open.count(server) == 1, "in a server: link accepted");
        c.Cancel(server);
        Check(c.open.empty(), "after the kick: nothing left open");
    }
    // The keep-alive that lands just after leaving (the loose link).
    {
        Client c;
        c.tickets = 1;
        c.Request(server);
        c.Cancel(server);
        c.Request(server);
        Check(c.open.empty(), "request after leaving: turned down, nothing open");
        c.tidy = false;
        c.Request(server);
        Check(c.open.count(server) == 1, "switch off: accepted as before");
    }
    // A link whose sign-in was never matched to a ticket (Cancel with no server).
    {
        Client c;
        c.tickets = 1;
        c.Request(other);
        c.Cancel(0);
        Check(c.open.empty() && c.closedByUs == 1, "unmatched link: closed by us when the ticket goes");
    }
    // Reconnect: a second ticket is taken before the first is cancelled.
    {
        Client c;
        c.tickets = 2;
        c.Request(server);
        c.Cancel(0);
        Check(c.open.count(server) == 1, "still holding a ticket: link kept");
        c.Cancel(server);
        Check(c.open.empty(), "last ticket gone: link closed");
    }
    // Not a game server: never answered here, as before.
    {
        Client c;
        c.tickets = 1;
        c.Request(server, false);
        Check(c.open.empty() && GcLinkRules::OnRequest(false, true, 1) == GcLinkRules::Request::Ignore,
            "player account request: ignored as before");
    }
    Check(!GcLinkRules::CloseAllAfterCancel(true, 0, 0), "nothing accepted: nothing to close");
    Check(!GcLinkRules::CloseAllAfterCancel(false, 0, 3), "switch off: nothing closed by us");
    Check(GcLinkRules::OnRequest(true, true, 0) == GcLinkRules::Request::TurnDown, "no ticket: turned down");
    Check(GcLinkRules::OnRequest(true, false, 0) == GcLinkRules::Request::Accept, "switch off, no ticket: accepted");

    std::printf("%d passed, %d failed\n", s_passed, s_failed);
    return s_failed ? 1 : 0;
}
