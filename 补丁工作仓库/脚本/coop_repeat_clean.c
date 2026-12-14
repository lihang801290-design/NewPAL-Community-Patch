/* R replay target validation v5 = v2 + AoE alive-enemy insurance.
 * v2: correct Wushen 0x1807 + lingzhu coop group, preserve special markers.
 * v5 addition: for an AoE marker (>=0x7EFF0000), also require at least one alive
 *   enemy; if none, return 0 so the prep_adapter cancels the repeat (same safety
 *   valve single-target skills already have). Belt-and-suspenders with the v4
 *   DB2F0 dead-target guard. */
typedef struct Actor Actor;
typedef struct { void *link; Actor *actor; } Node;
typedef struct { Node *first; unsigned count; } Roster;
struct Actor { int id; };

#define NATIVE(address, result, args) ((result (__cdecl *)args)(address))
#define SLOT(address) (*(Roster **)(address))
#define PROP NATIVE(0x4ddd60, int *, (const Actor *, int))
#define ACTOR_FLAG NATIVE(0x4cd2f0, int, (const void *, int))
#define TARGETABLE NATIVE(0x4d62e0, int, (const Actor *))
#define EXPORT __declspec(dllexport)
#define ACTOR_LIMIT 64

EXPORT int DamageCoops[32];
EXPORT unsigned DamageCoopCount;

static Actor *at(Roster *roster, unsigned index)
{
    Node *node;
    __asm {
        mov ecx, roster
        push index
        mov eax, 04cd170h
        call eax
        mov node, eax
    }
    return node ? node->actor : 0;
}

static int damage_coop(int id)
{
    unsigned i;
    for (i = 0; i < DamageCoopCount; ++i) {
        if (id == DamageCoops[i])
            return 1;
    }
    return 0;
}

static int enemy_hp(const Actor *actor)
{
    const int *hp;
    if (!actor || actor->id < 0 || ACTOR_FLAG((const char *)actor + 0x28, 2))
        return 0;
    hp = PROP(actor, 0x11);
    return hp && *hp > 0 ? *hp : 0;
}

static Actor *enemy_target(Roster *enemies, int previous)
{
    Actor *choice = 0;
    int highest = 0;
    unsigned i;
    if (!enemies || enemies->count > ACTOR_LIMIT)
        return 0;
    for (i = 0; i < enemies->count; ++i) {
        Actor *actor = at(enemies, i);
        int hp = enemy_hp(actor);
        if (!hp)
            continue;
        if (actor->id == previous)
            return actor;
        if (hp > highest) {
            choice = actor;
            highest = hp;
        }
    }
    return choice;
}

EXPORT int PrepareRepeatTargets(void)
{
    Roster *players = SLOT(0x599894);
    Roster *enemies = SLOT(0x599898);
    int *fields[ACTOR_LIMIT];
    int replacement[ACTOR_LIMIT];
    unsigned i, count = 0;
    if (!players || players->count > ACTOR_LIMIT)
        return 1;
    for (i = 0; i < players->count; ++i) {
        Actor *actor = at(players, i);
        const int *skill;
        int *target;
        Actor *enemy;
        if (!actor || !TARGETABLE(actor))
            continue;
        skill = PROP(actor, 0xb8);
        if (!skill || !damage_coop(*skill))
            continue;
        target = PROP(actor, 0xb9);
        if (target && (unsigned)*target >= 0x7eff0000u) {
            /* AoE marker preserved only if an enemy is still alive. */
            if (!enemy_target(enemies, -1))
                return 0;
            continue;
        }
        enemy = enemy_target(enemies, target ? *target : -1);
        if (!target || !enemy)
            return 0;
        if (enemy->id != *target) {
            fields[count] = target;
            replacement[count++] = enemy->id;
        }
    }
    for (i = 0; i < count; ++i)
        *fields[i] = replacement[i];
    return 1;
}
