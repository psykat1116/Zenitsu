# Known Bugs (server)

These bugs were found by running `test.sh` and by trying commands by hand
with `zenitsu-cli`. The same test script passes **50 of 50** against the real
Redis server, so every problem below is in **our server**, not in the client.

Status as of 2026-12-06. Line numbers point to the code at that date.

| # | Bug | How bad | Where |
|---|---|---|---|
| 1 | A new client can inherit a dead client's "subscribed" state and messages | High | [CommandHandler.cpp:146](../src/server/handler/CommandHandler.cpp#L146) |
| 2 | Values that contain a newline are cut short | High | most command branches in [CommandHandler.cpp](../src/server/handler/CommandHandler.cpp) |
| 3 | `CONFIG GET <unknown>` never answers, so the client hangs | High | [CommandHandler.cpp:954](../src/server/handler/CommandHandler.cpp#L954) |
| 4 | `SET … NX` / `SET … XX` are ignored | Medium | [CommandHandler.cpp:244](../src/server/handler/CommandHandler.cpp#L244) |
| 5 | `GEOADD` only adds the first member | Medium | [CommandHandler.cpp:1272](../src/server/handler/CommandHandler.cpp#L1272) |
| 6 | `GEODIST` ignores the unit and never returns nil | Medium | [CommandHandler.cpp:1377](../src/server/handler/CommandHandler.cpp#L1377) |
| 7 | `TYPE` says `none` for sorted sets | Low | [DataStore.cpp:215](../src/server/store/DataStore.cpp#L215) |
| 8 | Lower-case commands (`get`, `set`) are rejected | Low | [CommandHandler.cpp:163](../src/server/handler/CommandHandler.cpp#L163) |
| 9 | `UNSUBSCRIBE` from the last channel does not leave subscribe mode | Low | [CommandHandler.cpp:1033](../src/server/handler/CommandHandler.cpp#L1033) |
| 10 | `DEL` does not exist, but `test.sh` uses it | Low | [test.sh](../test.sh) |
| 11 | A command split across two network reads is lost | Medium | [Server.cpp:157](../src/server/network/Server.cpp#L157) |
| 12 | `PSYNC` replies with a hard-coded replication ID | Low | [CommandHandler.cpp:900](../src/server/handler/CommandHandler.cpp#L900) |
| 13 | A second, unreachable `CONFIG` branch | Cleanup | [CommandHandler.cpp:1582](../src/server/handler/CommandHandler.cpp#L1582) |

---

## 1. A new client can inherit a dead client's "subscribed" state and messages

**Steps**
```sh
zenitsu-cli SUBSCRIBE news      # then press Ctrl-C to quit this client
zenitsu-cli PUBLISH news hello
zenitsu-cli SET k v
```

**Expected**
```
(integer) 0
OK
```

**Actual**
```
1) "message"          <- the publisher received its own message
2) "news"
3) "hello"
(error) ERR Can't execute 'SET': only (P|S)SUBSCRIBE / ... are allowed in this context
```

**Why:** The server keys client state by socket number (fd). When a client
disconnects, `OnClientDisconnect()` does not clear `pub_sub_map[fd]`, and
`DataStore` does not remove the fd from `ClientChannels` / `ChannelSubscribers`.
Linux reuses fd numbers, so the next client to connect gets the old client's
"subscribed" state, and its channel messages too.

**Fix idea:** In `OnClientDisconnect()`, erase `pub_sub_map[fd]` and add a
`DataStore::UnsubscribeAll(fd)` that removes the fd from every channel.

---

## 2. Values that contain a newline are cut short

**Steps** (type these at the `zenitsu-cli` prompt)
```
SET note "line1\nline2"
GET note
```

**Expected:** `"line1\nline2"`
**Actual:** `"line1"`

**Why:** Command branches read arguments with `getline(ss, value, '\n')`.
RESP bulk strings are binary-safe: their length is given by `$<len>`, and the
data may contain `\n`. Splitting on `\n` breaks any value that contains one.

**Fix idea:** Parse the command **once** at the top of `Process()` into a
`vector<string>` using the `$<len>` lengths, and pass that vector to each
command. This also removes the copy-pasted `getline` code in every branch.

---

## 3. `CONFIG GET <unknown>` never answers

**Steps**
```sh
zenitsu-cli CONFIG GET maxmemory
```

**Expected:** `(empty array)` (or the value, if supported)
**Actual:** nothing; the client waits forever.

**Why:** The reply always starts with `*2\r\n` (an array of 2), but when the
key is not one of the known names, no elements are added. The client is still
waiting for the 2 promised elements.

**Fix idea:** Build the elements first, then write `*<count>` with the real count.

---

## 4. `SET … NX` / `SET … XX` are ignored

**Steps**
```sh
zenitsu-cli SET k first NX
zenitsu-cli SET k second NX     # k already exists, so this should do nothing
zenitsu-cli GET k
zenitsu-cli SET missing v XX    # key does not exist, so this should do nothing
```

**Expected:** `OK`, `(nil)`, `"first"`, `(nil)`
**Actual:** `OK`, `OK`, `"second"`, `OK`

**Why:** The `SET` branch only reads one option (`EX`/`PX` and its number).
`NX` and `XX` are never checked.

**Fix idea:** Loop over all options after the value, handling `NX`, `XX`,
`EX`, `PX` in any order.

---

## 5. `GEOADD` only adds the first member

**Steps**
```sh
zenitsu-cli GEOADD places 13.361389 38.115556 Palermo 15.087269 37.502669 Catania
zenitsu-cli GEOPOS places Catania
```

**Expected:** `(integer) 2`, then Catania's position
**Actual:** `(integer) 1`, then `(nil)`

**Why:** The branch reads exactly one `longitude latitude member` group.

**Fix idea:** Loop over the arguments in groups of three.

---

## 6. `GEODIST` ignores the unit and never returns nil

**Steps**
```sh
zenitsu-cli GEOADD g 13.361389 38.115556 Palermo
zenitsu-cli GEOADD g 15.087269 37.502669 Catania
zenitsu-cli GEODIST g Palermo Catania km
zenitsu-cli GEODIST g Palermo Nowhere
```

**Expected:** `"166.2742"`, then `(nil)`
**Actual:** `"166274.151570"` (meters), then `"-1.000000"`

**Why:** The unit argument (`m`, `km`, `mi`, `ft`) is never read, and the
`-1` "not found" value from `DataStore::GetDistance()` is sent as a normal
number. The result also uses `to_string()`, which always prints 6 decimals,
whereas Redis prints 4.

**Fix idea:** Read the unit and divide by 1000 / 1609.34 / 0.3048. If the
distance is `-1`, reply `$-1\r\n`.

---

## 7. `TYPE` says `none` for sorted sets

**Steps**
```sh
zenitsu-cli ZADD z 1 a
zenitsu-cli TYPE z
```

**Expected:** `zset`
**Actual:** `none`

**Why:** `DataStore::GetType()` checks strings, lists and streams, but not
`SetStorage`.

**Fix idea:** Add `if (SetStorage.count(key)) return "zset";`.

---

## 8. Lower-case commands are rejected

**Steps**
```sh
zenitsu-cli set k v
```

**Expected:** `OK` (Redis commands are case-insensitive)
**Actual:** `(error) ERR unknown command`

**Why:** `GetOperation()` returns the name exactly as sent, and the
branches compare it with upper-case strings.

**Fix idea:** Upper-case the result inside `GetOperation()`.

---

## 9. `UNSUBSCRIBE` from the last channel does not leave subscribe mode

**Steps** (type these at the `zenitsu-cli` prompt, with a server that has bug 1 fixed)
```
SUBSCRIBE ch
UNSUBSCRIBE ch
SET a 1
```

**Expected:** after the count drops to 0, `SET` works again.
**Actual:** `SET` is still refused with the "only (P|S)SUBSCRIBE … allowed" error.

**Why:** `UNSUBSCRIBE` updates the channel lists, but never sets
`pub_sub_map[client_fd_] = false` when the count reaches 0.

Note: `zenitsu-cli` itself stays in "listening" mode after `SUBSCRIBE`, just like
the official client, so this is easiest to see with a raw socket (for example
`nc localhost 6379`).

---

## 10. `DEL` does not exist, but `test.sh` uses it

`test.sh` runs `DEL` to clean up before and after each section. Our server
answers `ERR unknown command`, so keys from an earlier run can survive and
affect the next run (for example `RPUSH` counts start higher than expected).

**Fix idea:** Implement `DEL key [key ...]` (it returns how many keys were removed).

---

## 11. A command split across two network reads is lost

**Why:** `ZenitsuServer::Run()` reads up to 64 KB into a local string and runs
every *complete* command in it. If the last command is only partly there
(a large value, or a slow network), `FindCommandLength()` returns 0 and the
leftover bytes are thrown away. When the rest arrives, it does not start
with `*`, so it is dropped as well, and the client never gets a reply.

**Steps:** send a value larger than 64 KB, e.g.
```sh
zenitsu-cli SET big "$(head -c 100000 /dev/zero | tr '\0' 'a')"
```

**Fix idea:** Keep one `std::string` buffer per client fd (e.g.
`map<int, string>`), append each read to it, run all complete commands, and
keep the unfinished tail for next time. Clear it when the client disconnects.

---

## 12. `PSYNC` replies with a hard-coded replication ID

`main.cpp` creates a random ID for each server (`server_id`) and `INFO`
shows it as `master_replid`. But `PSYNC` always answers
`+FULLRESYNC 8371b4fb1155b71f4a04d3e1bc3e18c4a990aeeb 0`, so a replica
receives a different ID than the one `INFO` reports.

**Fix idea:** Use `server_id_` in the `FULLRESYNC` line.

---

## 13. A second, unreachable `CONFIG` branch

`Process()` has `else if (operation == "CONFIG")` twice (lines 954 and 1582).
The second one can never run (it also has a typo: `$11\r\appendfsync`). It should be deleted.
