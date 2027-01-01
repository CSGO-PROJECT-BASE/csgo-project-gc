// Part of refund.cpp: Both teams hear each other at half time and at the end
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// 6 Dec 2026: both teams can talk to each other at half time and once the
// match is over, the way CS:GO had it before 2015. The match configs keep
// the enemy team muted (live.cfg, live_wingman.cfg: sv_talk_enemy_living and
// sv_talk_enemy_dead 0); at half time and at the end of the match they are
// switched on, and put back to what they were when the next round starts.
// Spectators stay out (sv_full_alltalk is left alone). Built here, not in the
// plugin, as game features belong in the GC.
struct EnemyVoiceState
{
    bool open = false;
    float living = 0.0f;
    float dead = 0.0f;
};
EnemyVoiceState s_enemyVoice;

// Lets a team hear the other team when the round is over, if that is turned on.
void OpenEnemyVoice(const char *why)
{
    if (s_enemyVoice.open)
    {
        return;
    }

    float living = 0.0f, dead = 0.0f;
    if (!Refund::ServerConVarFloat("sv_talk_enemy_living", living))
    {
        living = 0.0f;
    }
    if (!Refund::ServerConVarFloat("sv_talk_enemy_dead", dead))
    {
        dead = 0.0f;
    }
    if (living >= 0.5f && dead >= 0.5f)
    {
        return; // already open (knife round, deathmatch): nothing to put back later
    }

    // Without this, every change also prints "Server cvar ... changed" in chat.
    Refund::ServerConVarQuiet("sv_talk_enemy_living");
    Refund::ServerConVarQuiet("sv_talk_enemy_dead");

    s_enemyVoice.open = true;
    s_enemyVoice.living = living;
    s_enemyVoice.dead = dead;
    Refund::ServerRunCommand("sv_talk_enemy_living 1; sv_talk_enemy_dead 1\n");
    Platform::Print("voice: both teams can talk (%s)\n", why);
}

void CloseEnemyVoice()
{
    if (!s_enemyVoice.open)
    {
        return;
    }
    s_enemyVoice.open = false;

    char command[96];
    snprintf(command, sizeof(command), "sv_talk_enemy_living %d; sv_talk_enemy_dead %d\n",
        s_enemyVoice.living >= 0.5f ? 1 : 0, s_enemyVoice.dead >= 0.5f ? 1 : 0);
    Refund::ServerRunCommand(command);
    Platform::Print("voice: teams back to their own voice chat\n");
}

