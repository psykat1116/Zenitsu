# Design Document

This document explains **how Zenitsu works inside**. For how to build and
run it, see [README.md](../README.md). For known problems, see [BUGS.md](BUGS.md).

---

## 1. The big picture

There are two programs:

- **`zenitsu-cli` (client):** you type commands here.
- **`zenitsu` (server):** keeps the data and answers commands.

They talk over TCP using **RESP**, the Redis wire format.

```mermaid
flowchart LR
    User([You]) -- "SET name Alice" --> CLI[zenitsu-cli]
    CLI -- "RESP bytes" --> Server[zenitsu server]
    Server -- "RESP bytes" --> CLI
    CLI -- "OK" --> User
```

### Folder layout

```
src/
├── client/   the zenitsu-cli program
├── server/   the zenitsu server
├── common/   code both programs use
└── db/       data files (.rdb) only
docs/         this file and BUGS.md
```

Every `#include` is written from `src/`, for example
`#include "server/store/DataStore.h"`, so it is always clear which
program a file belongs to.

---

## 2. What RESP looks like

The client sends every command as an **array of strings**:

```
SET name Alice   ──►   *3\r\n $3\r\nSET\r\n $4\r\nname\r\n $5\r\nAlice\r\n
```

- `*3` means "an array of 3 items".
- `$4` means "the next string is 4 bytes long".
- `\r\n` ends every line.

The server's reply starts with one byte that tells its type:

| First byte | Type | Example | zenitsu-cli shows |
|---|---|---|---|
| `+` | Status | `+OK` | `OK` |
| `-` | Error | `-ERR bad` | `(error) ERR bad` |
| `:` | Number | `:3` | `(integer) 3` |
| `$` | String | `$5\r\nAlice` | `"Alice"` |
| `*` | Array | `*2 …` | `1) …` `2) …` |

---

## 3. The client

The user only types **plain text**. The client turns it into RESP before
sending, and turns the RESP reply back into plain text before printing.
Each step lives in its own folder inside `src/client/`.

```mermaid
flowchart TB
    A["You type:<br/>SET name &quot;Alice&quot;"] --> T[Tokenizer<br/>split into words]
    T -- "{SET, name, Alice}" --> H[ClientHandler]
    H -- "EncodeCommand()" --> E[Resp.h<br/>encode]
    E -- "RESP bytes" --> C[Connection<br/>TCP socket]
    C <--> S[(Server)]
    C -- "RESP bytes" --> D[Resp.h<br/>RespDecoder]
    D -- "Reply object" --> F[Formatter]
    F -- "OK" --> P["Printed on screen"]
```

| Folder | File | Job | Knows RESP? | Knows sockets? |
|---|---|---|---|---|
| `app/` | `Options` | Reads flags like `-h`, `-p`, `--raw` | no | no |
| `app/` | `Session` | Runs the prompt or a one-shot command | no | no |
| `input/` | `Tokenizer` | Splits a line into words, handles quotes | no | no |
| `handler/` | `ClientHandler` | Encode → send, receive → decode | uses `Resp` | uses `Connection` |
| `protocol/` | `Resp` | `EncodeCommand()` and `RespDecoder` | **yes** | no |
| `protocol/` | `Reply` | One decoded answer (type + text + children) | no | no |
| `network/` | `Connection` | Opens the socket, sends/receives raw bytes | no | **yes** |
| `output/` | `Formatter` | Turns a `Reply` into text | no | no |

Each folder only depends on the folders below it:

```mermaid
flowchart TB
    app["app/<br/>Options, Session"] --> input["input/<br/>Tokenizer"]
    app --> handler["handler/<br/>ClientHandler"]
    app --> output["output/<br/>Formatter"]
    handler --> protocol["protocol/<br/>Resp, Reply"]
    handler --> network["network/<br/>Connection"]
    output --> protocol
```

**Partial replies:** a reply can arrive in pieces. `RespDecoder` keeps the
bytes in a buffer and only returns a `Reply` once the whole thing has arrived.

---

## 4. The server

### 4.1 Parts

```mermaid
flowchart TB
    Main[main.cpp<br/>reads flags, builds everything] --> Server
    Main --> Repl[Replication<br/>connects to a master]
    Server[ZenitsuServer<br/>epoll loop] -- "one command" --> Handler[CommandHandler<br/>runs the command]
    Handler --> Store[DataStore<br/>data in memory]
    Handler --> AOF[(AOF files)]
    Store --> RDB[RDB<br/>reads dump.rdb]
    Handler -- "write commands" --> Replicas[(Replicas)]
```

All server code is in `src/server/`:

| Folder | Class | Job |
|---|---|---|
| `server/` | `main.cpp` | Reads flags, creates the parts, starts the loop |
| `server/` | `types.h` | Small data structs shared by the server parts |
| `server/network/` | `ZenitsuServer` | Accepts clients, reads bytes, sends replies |
| `server/handler/` | `CommandHandler` | Decides what each command does |
| `server/store/` | `DataStore` | Stores strings, lists, sorted sets, streams, geo, users |
| `server/persistence/` | `RDB` | Reads RDB snapshot files |
| `server/replication/` | `Replication` | Replica side of the master handshake |
| `server/utils/` | helpers | `Geo.h` (location maths), `SHA.h` (SHA-256 for passwords) |
| `common/` | helper | `Socket.h` (send all bytes), used by server **and** client |

### 4.2 Startup

```mermaid
flowchart TB
    A[Read command-line flags] --> B{--appendonly yes?}
    B -- yes --> C[Create AOF folder<br/>and manifest if missing]
    B -- no --> D
    C --> D{--replicaof given?}
    D -- yes --> E[Connect to master<br/>and do the handshake]
    D -- no --> F
    E --> F[Load dump.rdb into DataStore]
    F --> G[Replay AOF commands]
    G --> H[Open port and start the epoll loop]
```

### 4.3 The event loop

The server has **one thread**. It uses Linux `epoll` to wait until any
socket has something to read.

```mermaid
flowchart TB
    W["epoll_wait()<br/>(sleeps until data arrives,<br/>or until the next timeout)"] --> N{Which socket?}
    N -- listening socket --> Acc[Accept new client]
    N -- client socket --> R[Read bytes]
    R --> Z{0 bytes?}
    Z -- yes --> X[Client left:<br/>clean up and close]
    Z -- no --> Split[Split into complete commands]
    Split --> P["CommandHandler.Process()"]
    P --> Send[Send the reply]
    Acc --> T
    X --> T
    Send --> T[Answer timed-out BLPOP / XREAD<br/>Finish WAIT if ready]
    T --> W
```

The `epoll_wait` timeout comes from `GetNextTimeOutMs()`: the time until the
earliest blocked client (BLPOP / XREAD BLOCK) or pending `WAIT` runs out.

### 4.4 One command, start to finish

```mermaid
sequenceDiagram
    participant C as zenitsu-cli
    participant S as ZenitsuServer
    participant H as CommandHandler
    participant D as DataStore
    participant R as Replicas

    C->>S: *3 $3 SET $4 name $5 Alice
    S->>H: Process(command)
    H->>H: Logged in? In MULTI? Subscribed?
    H->>D: SetString("name", "Alice")
    H->>R: same bytes (only if this is a master)
    H-->>S: "+OK"
    S-->>C: +OK
```

Before running a command, `Process()` checks:
1. **Logged in?** If not, reply `-NOAUTH`.
2. **Inside `MULTI`?** If so, store the command and reply `+QUEUED`.
3. **In subscribe mode?** If so, only (UN)SUBSCRIBE, PING and QUIT are allowed.

### 4.5 Where data is kept

| Data type | Stored in | Shape |
|---|---|---|
| Strings | `Storage` | key → value + optional expiry time |
| Lists | `ListStorage` | key → deque of strings |
| Sorted sets | `SetStorage` | key → (member → score) + set ordered by score |
| Geo | `SetStorage` | Same as sorted sets; the score is a geohash |
| Streams | `StreamStorage` | key → list of entries (ID + fields) |
| Users | `UserStorage` | name → flags + SHA-256 password hash |
| Pub/Sub | `ChannelSubscribers`, `ClientChannels` | channel ↔ client sockets |

**Expiry:** a string with a TTL is only checked when someone reads it
(`GET`). If it has expired, it is deleted then. There is no background cleanup.

**Geo:** latitude and longitude are each turned into a 26-bit number, and the
bits are interleaved into one 52-bit number. That number is used as the
sorted-set score. Distances use the Haversine formula.

---

## 5. Blocking commands (BLPOP)

A blocked client gets **no reply** until data arrives or its timeout ends.
The thread itself never blocks; the client just waits in a queue.

```mermaid
sequenceDiagram
    participant A as Client A
    participant B as Client B
    participant H as CommandHandler
    participant D as DataStore

    A->>H: BLPOP jobs 0
    H->>D: BlockClient("jobs", A)
    Note over A: waits (no reply yet)
    B->>H: RPUSH jobs task1
    H->>D: SetListBack("jobs", task1)
    H->>D: NotifyBlockedClient("jobs")
    D-->>H: (A, "task1")
    H-->>A: ["jobs", "task1"]
    H-->>B: (integer) 1
```

`XREAD BLOCK` works the same way, using `BlockStreamClient()` and
`DrainBlockedStreamClients()`.

---

## 6. Transactions (MULTI / EXEC / WATCH)

```mermaid
stateDiagram-v2
    [*] --> Normal
    Normal --> Queuing: MULTI
    Queuing --> Queuing: any command → +QUEUED
    Queuing --> Normal: EXEC → run all queued commands
    Queuing --> Normal: DISCARD → throw them away
```

`WATCH key` marks a key. If anyone changes it before `EXEC`, the
transaction is cancelled and `EXEC` returns nil.

---

## 7. Saving data to disk

### RDB (snapshot)
- On startup, `RDB::Parse()` reads `<dir>/<dbfilename>` and loads every
  string key (with its expiry) into `DataStore`.
- The server **never writes** an RDB file.
- `src/db/empty.rdb` is a valid, empty snapshot. At build time,
  `CMakeLists.txt` turns it into `build/generated/EmptyRDB.h`
  (a C++ byte array), and the server sends those bytes to new replicas.

### AOF (append-only log)
- Turned on with `--appendonly yes`.
- Every write command is appended, as raw RESP, to
  `appendonlydir/appendonly.aof.1.incr.aof`.
- `appendonly.aof.manifest` lists which AOF files exist.
- On startup, `ReplayAOF()` runs every saved command again to rebuild the data.

```
appendonlydir/
├── appendonly.aof.manifest      list of AOF files
└── appendonly.aof.1.incr.aof    the write commands, as RESP
```

---

## 8. Replication (master → replica)

Start a replica with `--replicaof "<host> <port>"`. It connects to the master
and runs this handshake:

```mermaid
sequenceDiagram
    participant R as Replica
    participant M as Master

    R->>M: PING
    M-->>R: +PONG
    R->>M: REPLCONF listening-port 6380
    M-->>R: +OK
    R->>M: REPLCONF capa psync2
    M-->>R: +OK
    R->>M: PSYNC ? -1
    M-->>R: +FULLRESYNC (replication id) 0
    M-->>R: $88 + empty RDB file (88 bytes)
    loop after the handshake
        M->>R: every write command (SET, RPUSH, ...)
    end
```

- The master sends every write command to all replicas and counts the bytes
  sent (`master_offset`).
- `WAIT <n> <timeout>` waits until `n` replicas confirm (with `REPLCONF ACK`)
  that they have received everything, or the timeout passes.

---

## 9. Server flags

| Flag | Default | Meaning |
|---|---|---|
| `--port` | `6379` | Port to listen on |
| `--dir` | current folder | Folder for RDB and AOF files |
| `--dbfilename` | `dump.rdb` | RDB file name |
| `--appendonly` | `no` | `yes` turns on the AOF log |
| `--appenddirname` | `appendonlydir` | AOF folder name |
| `--appendfilename` | `appendonly.aof` | AOF base file name |
| `--appendfsync` | `everysec` | Stored and shown by `CONFIG GET`; not used yet |
| `--replicaof "<host> <port>"` | not set | Start as a replica of that master |

---

## 10. Why it is built this way

| Choice | Reason |
|---|---|
| One thread + `epoll` | No locks needed around the data. Blocked clients wait in queues instead of tying up threads. |
| Replicas get the **original bytes** of each write | No re-encoding, and byte counts for `WAIT` stay exact. |
| Expiry checked only on read | Simple. The cost: expired keys stay in memory until someone reads them. |
| AOF for saving, RDB only for loading | Every write is saved right away; no need for a snapshot writer yet. |
| Client split into small layers | Only `Resp` knows the wire format and only `Connection` knows sockets, so each part is easy to test and change. |
