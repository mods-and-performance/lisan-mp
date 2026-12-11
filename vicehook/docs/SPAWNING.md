# Spawning entities: research notes

Status (2026-12-01): objects, vehicles and peds spawn (ViceHook's `spawnObject`, `spawnVehicle`, `spawnPed`). See
"Results" below for how this was worked out. This page records what
the game does, what is known to work elsewhere, and the experiments that ViceHook's console and
tracer make possible. Addresses are RVAs in the Xbox Series build 1.0.2.1 (`game_scarlett_master.exe`,
PE timestamp `1794606036`); add them to the game image base (`getGameBase()`, or `info` in the console).

Much of this builds on the published notes of ScriptHook VI
([modpapi/scripthook-vi](https://github.com/modpapi/scripthook-vi): `docs/NATIVEDB.md` §7,
`docs/TRAINER.md` §5, PR #2). Facts taken from there are marked *(SHVI)*. The rest was read in the
binary for this page.

## 1. There is no CREATE_PED

GTA VI creates entities through **async** natives. Each one returns a task object, not an entity, and
the entity appears in the task once the request completes.

| Native | Handler | Cells | Calls |
|---|---|---|---|
| `VI_CREATE_PED_ASYNC` | `0x4BC8CF0` | 14 | `0x4BEDAB0` → `0x115B2F0` |
| `VI_CREATE_VEHICLE_ASYNC` | `0x4A80260` | 14 | `0x4AB82C0` |
| `VI_CREATE_OBJECT_ASYNC` | `0x4C129C0` | 11 | `0x4C22070` |

What each handler does with its cells (read from the handlers):

- **Ped:** cell 0 is the model key (u64). Cells 1-2 are the position (a `Vector3`) and cell 3 is the heading (a float). Cells 4, 5 and 6 are flags, tested as `!= 0`. Cell 7 is **not read**. Cells 8-9 are a 12-byte block `{u64, u32}`, passed by pointer. Cell 10 is a flag. Cells 11-12 are passed on as two 64-bit values. Cell 13 is an int: the task type token. The result is one cell, the task.
- **Vehicle:** cells 0-11 are a 96-byte block, copied by value. Cell 12 is a u64 (the cancellation token *(SHVI)*). Cell 13 is the task type token. The block layout from the game's own initializer *(SHVI)*: model u64 at `+0x00`, `-1` at `+0x1C`, position at `+0x20`, heading at `+0x30`, flag bytes at `+0x38..+0x4D`, and `-1.0f` at `+0x54`.
- **Object:** cell 0 is the model key. Cells 1-2 are the position. Cells 3, 4, 6 and 7 are flags. Cell 5 is **not read**. Cell 8 is an int. Cell 9 is a u64 (the cancellation token). Cell 10 is the task type token.

## 2. Why a plain call fails

1. **The task type token belongs to the calling script program.** `0x192D3C0` builds the task. It reads the current script thread from TLS (`gs:[0x58]`), asks it for its program, and binary-searches that program's type table (`+0x148`, with the count at `+0x144`) for the token. A token with bit 31 set takes the built-in type table instead. The built-in `Task` (`0x8000002E`) and the open `Task`1` (`0x8000002F`) both crashed the game when a plugin passed them *(SHVI, runs 8-9)*. Scripts push the token as a float constant *(SHVI)*.
2. **The task is weakly held.** It is registered in GC handle table 0, which is weak, so the script runtime reclaims it within a frame unless a script keeps a reference to it. A strong handle from the engine's helper `0x381A110(holder[4], object)` keeps it alive, and `0x205D410(holder)` releases it *(SHVI)*.
3. **Model keys are 64-bit.** `0xBF810` looks a model up by comparing the whole 8-byte key in a hash table, so a 32-bit hash is not a model. The player's key is `0x6B13B6B43F959856` *(SHVI)*. `natives.h` still types model parameters as the 32-bit `Hash`. The console keeps 64-bit keys whole (`GET_ENTITY_MODEL veh` shows one).
4. **Script heaps.** The task is a pooled script object. Heaps 1 and 2 have pool regions for it and heap 0 has none, so creating it under heap 0 faults in the allocator (`0x6728F0`) *(SHVI)*.

### How the task is built (`0x192D3C0`, read for this page)

1. **Type lookup.** The program's type table entries are 24 bytes and sorted. The token is the dword at `+0x14`. The entry's `+0x10` is the
   token base, and `[[entry] + 0x30]` is an array of **136-byte type records**, indexed by `token - base`. A
   record with a negative dword at `+0x6C` is refused (the error path).
2. **Allocation.** `0x12D1D40(record, 0)` allocates the task object. `0x5171EC0` / `0x5171EF0` bracket the work:
   the first returns a state, and the second restores it.
3. **Handle.** The heap context is TLS `gs:[0x58]` → `[0]` → `+0x1470`. A free slot is popped from a lock-free list at `+0x1588`,
   which carries an ABA counter in its top 16 bits. The slot array is at `+0x1590`, with its stride at `+0x159C`. The slot is set to
   `object | 1 << 56`, its bit is set in the in-use bitmap at `+0x15A0` and cleared in `+0x15B0`, and the high-water mark at `+0x15C0`
   is raised. The handle id is `0x80000000 | heap << 28 | slot << 4`, where the heap number is at context `+0x17D0` and the table is 0, the weak one.
   This agrees with ScriptHook VI's description (`+5512`, `+5520`, `+5536`, `+5552`).
4. **The block returned to the native** is `{+0x00 object, +0x08 u32 from 0x5171EC0, +0x10 object, +0x18 handle
   (filled by 0x192D780), +0x20 byte 0, +0x28 16 zero bytes}`.

### Where the result lands (`0xBCCB60`, read for this page)

The completion copies the result into the task object. The copy starts after the object's 24-byte header, at
`object + 0x18 + pad`. The type record's byte `+0x72` sets `pad`: it is 16 when that byte is 3, and otherwise `1 << byte`.
The copy is clamped to the record's `(u16)(dword +0x70 - byte +0x73)`, adjusted for the pad. When the destination
lies inside the managed heap, the copy goes through a GC write-barrier routine (`0x53C7FE0`); otherwise it is a plain copy
(`0x5F40570`). For the creation tasks the pad is 16, so the 16-byte entity reference sits at
**`+0x28`**. That matches what ScriptHook VI saw in game, and is what `peek $n` should show once the status reaches 5.

So a plugin that wants to keep a task alive has two options: take a strong handle the way the engine does (`0x381A110` *(SHVI)*), or hold
the object through the same slot machinery with a table other than 0.

A finished task has status 5 and holds the entity reference at `+0x28`. Status 3 means it is still running. Creation takes about 200 ms *(SHVI)*.

## 3. What has worked (ScriptHook VI)

ScriptHook VI spawns peds and objects by **running the game's own script wrapper functions** in the
`native` module (`func_018247` for peds, `func_01BE38` for objects). Those wrappers pass a valid closed
`Task<T>` token themselves. The call runs under script heap 2, and the returned task is pinned with the
helper pair above until its result is read. Vehicles go through a copy of the ped wrapper with the type token
`0xAFA` and the vehicle native swapped in *(SHVI)*. Their route needs a script VM function caller, which
ViceHook doesn't have.

## 4. A possibly shorter route for ViceHook

ViceHook's plugin scripts always run **inside a real game script's native call** (the tick is a detour
of `PLAYER_PED_ID`, pinned to one elected script thread). So the "current script program" the task
constructor looks at is a real, running game program, and that program has its own type table. If that
program, or any script ViceHook can run under, has a closed `Task<T>` for a creation result, then a
direct call with its token should build a valid task under the program's own heap. That would leave
only pinning to solve.

Experiments, in order. Each one is a console session, and nothing needs a rebuild:

1. **Capture the real calls.** `trace VI_CREATE_*`, then play for a while (traffic and peds spawn all
   the time). `ViceTrace.log` gets each distinct call with its cells, its result (the task pointer) and
   the calling thread id. The last cell of each call is the token its program used. Compare the thread
   ids with the one `ViceHook.log` names ("plugin scripts run in game script thread N").
   First run (2026-11-30, free roam, 45 s): **no calls at all** to the four `VI_CREATE_*` natives or to
   `VI_GIVE_ITEM_TO_PED_ASYNC`. So ambient traffic and pedestrians are not created through them.
   Trace again during a mission start or a scripted scene that brings in characters or cars.
2. **Find a model key.** `GET_ENTITY_MODEL veh` (in a car) or `GET_ENTITY_MODEL me` gives a full key.
3. **Call with a captured token.** For an object, which takes the fewest cells:
   `VI_CREATE_OBJECT_ASYNC <key> here false false 0 false false 0 0 <token>`. Then run `peek $1 64` straight
   away, and again over the next frames. Watch the status, and whether `+0x28` gets an entity before
   the task is reclaimed.
4. **If the token is not in the elected program,** read that program's type table with `peek` (sorted 24-byte
   entries at the program's `+0x148`, count at `+0x144`; the token is the dword at entry `+0x14`) to find a closed task type. The other option is to
   move the tick's election to the thread whose program made the captured calls.
5. **Pin.** `pin $1` in the console, in the same line batch as the create call, so the task is held before
   the next frame. It calls `0x381A110(holder, task)` on the game script thread and prints the strong handle
   id. Then `peek $1 64` until the status reaches 5 and `+0x28` holds the entity; `unpin 0` releases it. Both helpers
   take the holder in `rcx`. Pin reads the script heap context from TLS (`gs:[0x58]` → `+0x1470`/`+0x1478`) and
   returns early if it is null. Release reads the handle id from the holder's first dword.

### Results (2026-12-01, with `tests/spawnlab.cpp`)

- **Captured tokens.** These were the last cell of the game's own calls, seen within 20 s of loading a save. Vehicle `2810` (= `0xAFA`) came from threads 32 and 33. Object `35599` came from thread 29 and `1443` from thread 32. World item `36620` came from thread 7, which is ViceHook's thread.
- **Type ranges.** Thread 7's program has 4 ranges: `[0]` tokens 0..29307, `[1]` 29308..33335 (the module with hash `0x48391B87`), `[2]` 33336..44356 and `[3]` 44357..46574. Range `[0]` looks shared by every program. That is why `2810` is the same in two threads. Tokens in it (`2810`, `1443`) are safe to use from any thread. A token in a higher range (`35599`) means a different type in another program.
- **TLS under VIctory.** VIctory rewrites the game's `mov reg, gs:[0x58]` as a call to a thunk that returns `gs:[0x58] + 0x80`. So code outside the game must read the game's TLS block at `[gs:[0x58] + 0x80]`, not `[gs:[0x58]]`.
- **A create call works.**
  - The call: `VI_CREATE_OBJECT_ASYNC(0x69A90EE1885248A2, pos, false, true, 0, false, false, 0, 0, 1443)` from a plugin script on thread 7. It returned a task whose `+0x00` is the type record and whose status byte at `+0x12` is 3.
  - The pin: `0x381A110` gave a strong handle `0x80000000 | heap<<28 | slot<<4 | 2`.
  - Moving the task: the **GC moves the task** within a frame. Its current address is in the strong slot: heap context `[TLS block + 0x1470]` → `[+0x1610] + slot × [+0x161C]`, with the value `object | 1 << 56`.
  - Completion: one frame later the moved task had status 5. `+0x28` held an entity reference, `DOES_ENTITY_EXIST` was true, and its coordinates were the requested position.
- **But the game crashed 2 s later.** It was an access violation at game `+0x53822C6`, inside a heap walk. The walk skips `0xCCCC…` fill and checks each 0x40-byte slot's header. It found a bad word in the slot just after the moved task (`task + 0x40`), so something wrote into freed memory. The two most likely causes:
  1. The first test released its pin (`0x205D410`) before its task had finished. Its loop stopped on garbage it read at the task's old address.
  2. Releasing a finished task is itself wrong in this context.
- **Correction: token numbers are per program.** Each program lists its modules in its own order. The same module
  appeared as range `[0]` (base 0) in one run and as range `[1]` (base 6957) in the next. So `1443` means a different
  type in different programs. Test 2 above used a different type record (`0x59F31DE48`) from tests 1, 3 and 4. That
  wrong type is the likeliest cause of its crash, as ScriptHook VI's run 8 warned.
- **A type's identity is the hash at its record's `+0x10`.** The tracer now logs it for every `*_ASYNC` call:
  the returned task's `+0x00` is the record. The game's object creates use task type **`0x5A67CA801EB43EC7`** in
  every program, under tokens `35599` (thread 28) and `1443` (thread 31). The type `0x0C8398300DD37222`
  (index 1443 of module `0x548000000`) finishes with an error result: `+0x20` is non-zero and `+0x28` holds the
  constant `0x84CC9C88D7FD3A31`.
- **Working recipe (test 5, 2026-12-01):**
  1. Find the token for type `0x5A67CA801EB43EC7` in the calling program by scanning its type ranges
     for the hash (`tokenForType` in `tests/spawnlab.cpp`).
  2. Call `VI_CREATE_OBJECT_ASYNC(key, pos, false, true, 0, false, false, 0, 0, token)`.
  3. Pin the task with `0x381A110` and follow the strong slot.

  Two frames later: status 5, `+0x20` = 0, and `+0x28` holds an entity that exists at the requested position. The model needs no
  `REQUEST_MODEL` first (it reported loaded).
- **Vehicles (test 6):** the same recipe works with task type **`0xB160382E3F59FF92`** and the 96-byte block from §1. The block's
  `+0x08`, which the game fills per model, can be 0 (test 8).
- **Releasing the pin** (`0x205D410`) once the status is 5 is safe: the game ran on for 2 minutes after it (test 7).
  Only a release while the task is still running corrupts the heap.
- **In ViceHook:** `src/spawn.cpp` (`spawnObject`, `spawnVehicle`, `spawnPed`, and the console's `spawn`) does all of this.
- **Peds (test 9):** a mission scene's `VI_CREATE_PED_ASYNC` calls showed ped task type **`0x50C400F33D4A0D55`** and the cells:
  model, position, heading, `true, false, true`, (unread), a u64 that changes per call, `-15793149`, `true`, two cells
  `{0, managed object}`, token. With 0 for the per-call u64 and both last cells, the ped spawned at the requested
  position.
  - **Why not guess:** the object and vehicle task records are closed generics of the built-in `Task`1`: dword
    `+0x34` = `0x8000002F`, `+0x20` is the same for both, and the high dword of `+0x18` is the index in the defining
    module (1443 and 2810). One program has 126 such types, and `T` isn't readable from the record. So the ped's
    task type can't be picked out without seeing the game use it, and a wrong type can crash the game later (test 2).

Offline alternative to step 1: the script programs ship in `script.rpf` (4 MB) and
`pack/story000/story000_script.rpf` (78 MB), in the new `RPF9` archive format (magic `9FPR`). Reading a token
straight from a program's type table there would mean decoding that archive format and the program format first.
Tracing in game is much cheaper.

Caveats: every address here is for this one build. A wrong token can corrupt the script heap and crash
the game later rather than at once, as ScriptHook VI's run 8 did. Run these experiments on a save you
don't mind losing.
