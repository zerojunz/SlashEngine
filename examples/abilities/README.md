# Abilities

A mage and a goblin with an `AbilitySystem` each, from
[abilities/magic.abilities.json](abilities/magic.abilities.json): attributes (health, mana,
power), effects and abilities, as Unreal's Gameplay Ability System. [calls.jsonl](calls.jsonl)
sends the calls an agent makes over MCP or JSON-RPC and [results.jsonl](results.jsonl) holds the
replies:

1. `ability.get` shows each ability ready against the goblin.
2. `ability.activate` casts the firebolt: it costs 20 mana and starts a two-second cooldown,
   its bolt takes 5 plus the mage's power from the goblin's health at once, and its burn takes 4
   now and every second, tagging the goblin `status.burning`. Cast again at once, it says it is
   cooling down.
3. Two seconds on, the burn has ticked twice more. A stun (`ability.apply`) blocks the firebolt,
   which `check` reports without changing anything; `purify` removes every `status` effect.
4. The third firebolt brings the goblin's health to 0 and stacks its burn: it is tagged `dead`,
   which blocks its own firebolt in `ability.get`, and `events.read` lists
   `ability_activated`, `effect_applied`, `effect_removed` and `attribute_emptied` as they
   happened.

The file's members are in [scene-format](../../docs/reference/scene-format.md#abilities).
