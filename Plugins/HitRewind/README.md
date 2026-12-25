# HitRewind

Lag-compensated hits for guns, shotguns, projectiles and melee. The server remembers where every
target was, looks back to the moment the shooter was seeing, and decides. Impossible shots are
refused with a reason.

## Use it

1. Add **Hit Rewind Target Component** to everything that can be shot (zombies, players). It takes its
   shapes from the bodies of the mesh's physics asset, or without one from the capsule.
2. Add **Hit Rewind Shooter Component** to the player pawn and fill in `Weapons`.
3. On the machine that controls the pawn, call `FireFromView` every frame while the trigger is held.
   It returns false until the weapon is ready.

```cpp
// Constructor of the character. Clients and server must have the same Weapons.
Shooter = CreateDefaultSubobject<UHitRewindShooterComponent>(TEXT("Shooter"));
FHitRewindWeapon Shotgun;
Shotgun.Damage = 12;          // per pellet
Shotgun.Pellets = 8;
Shotgun.SpreadDegrees = 4;
Shotgun.FireInterval = 0.8f;
Shooter->Weapons = {Shotgun};

// Tick of the character, or an input event:
if (bTriggerHeld)
{
	Shooter->FireFromView(0);
}
```

Blueprint: `Event Tick` > `Branch (trigger held)` > `Fire From View (Weapon 0)`.

Damage arrives through Unreal's `ApplyPointDamage`, so `Event Point Damage` and `TakeDamage` work as
usual. When a target dies but stays in the level, or returns to a pool, call `SetHittable(false)` on
the server, and `SetHittable(true)` when it comes back.

| Event | Where | Use it for |
|---|---|---|
| `OnShotFired` | shooter at once, other clients when they hear | muzzle flash, tracers along `Directions`, impacts |
| `OnShotResult` | server and shooter | hit markers (`Damage > 0`), explosions at `End` on the server |

**Weapon kinds.** One `Fire` serves all three.

- `Bullet`: hits at once. `MaxTargets` and `PierceDamageScale` let it pass through bodies.
- `Melee`: set `Range` to about 200. Play the animation yourself and call `Fire` when the part that can
  hit ends; the sweep covers the last `SwingSeconds` along `ArcDegrees`.
- `Projectile`: the server flies it. Spawn a visual from `OnShotFired`, `CatchUpSeconds` along its way,
  and remove it when the result with the same `Number` has `bFinal`.

**Ammunition.** `StartingAmmo` -1 is not counted; 0 means the weapon must be given with `SetAmmo` on
the server. Reload by calling `SetAmmo` on the server. `GetAmmo` on the client includes shots under way.

**Teams.** Give players' target and shooter components the same `Team` (not 0) to turn off friendly fire.

**Bots** use the same component: call `Fire` on the server.

## Settings

Project Settings > Game > Hit Rewind.

| Setting | Default | Meaning |
|---|---|---|
| `MaxRewindSeconds` | 0.5 s | never look further back |
| `InterpolationDelaySeconds` | 0 s | leave at 0 for Character Movement; set it if you buffer snapshots yourself |
| `PoseSamplesPerSecond` | 30 Hz | how often bones are read |
| `PlayerCoverGraceSeconds` | 0.15 s | a player behind cover for longer cannot be hit any more |
| `MaxProjectileCatchUpSeconds` | 0.35 s | head start of a projectile to make up for delay |
| `SeenHitToleranceCm` | 6 cm | allowed miss for a target the shooter saw being hit |
| `OriginToleranceCm` | 80 cm | allowed distance from the eyes the server knows |
| `WorldChannel` | Visibility | what blocks this channel stops shots; pawns and targets do not |
| `AnimateWithinCm` | 4000 cm | targets this close to a player are animated on the server |

On the target: `Shapes` (your own instead of automatic), `HeadDamageScale` 2, `LimbDamageScale` 0.75,
`CoverGraceSeconds`, `bAnimateOnServer`.

**Dedicated servers** normally skip bones. The component switches the mesh to
`AlwaysTickPoseAndRefreshBones` while a player is near, and back afterwards. If the server does not run
your animation Blueprint, shapes stay in their last pose and only the position is rewound.

## Multiplayer

- The server owns hits, damage, ammunition, spread and the history.
- A client sends one reliable request per shot: number, weapon, origin, direction, the moment it was
  seeing and what it saw being hit. The last two are hints that only choose within the tolerances.
- The server checks numbers (no replays), permission, fire rate, ammunition, origin and whether a wall
  is between shooter and origin. See `EHitRewindVerdict`. Refused shots cost no ammunition.
- The shooter sees the predicted shot at once and the decision one round trip later. Others see an
  unreliable event with a pellet pattern of their own.
- Late joiners need nothing: `GetAmmo`, `IsFiringAllowed`, `IsHittable` and `Team` are replicated.
- Put the shooter component on the pawn. On a controller others get no `OnShotFired`, and it stops working
  after seamless travel.

## Is it working?

- `HitRewind.Debug 1` on the server draws the tested shapes in red on the shooter's screen.
- `HitRewind.Report` on the server logs one line per shooter: refused, hit and weak-spot rates, round
  trip, rewind. `GetReport` returns the same. Flags such as `bShiftsTime` are for a person to look at;
  nothing is ever punished.
- `correction` in that line should stay near 0. If it stays at -30 ms, clients draw 30 ms later than
  `InterpolationDelaySeconds` says: add 0.03.
- Many `OriginTooFar`: `Fire` was called with a muzzle or camera position. Pass the pawn's eyes
  (`GetActorEyesViewPoint`) or use `FireFromView`.

## Limits

- Not yet compiled or run in Unreal. The core is tested on its own; the Unreal layer only matches
  hand-written stand-ins.
- Walls and doors are tested where they are now, not where they were. Bullets do not go through walls.
- At most 32 shapes per target, within 20 m of its root, on uniformly scaled meshes. Call
  `RefreshShapes` on every machine after changing the mesh or scale.
- Things attached to a pawn or target do not stop shots. Give a shield shapes of its own.
- The fire rate is shared: after a shot, any weapon of the component waits for that shot's interval.
- A modified client can read its own spread and aim against it, and can gain up to `MaxRewindSeconds`
  by answering late. Aim bots are only reported, not prevented.
- On a listen server Unreal smooths the meshes of remote players, so hits on them there are judged
  against the smoothed position.
