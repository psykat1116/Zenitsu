# Zenitsu

Zenitsu is a small database, written from scratch in C++, that keeps data
in memory. You send it short text commands like `SET name Alice` or
`GET name`, and it answers right away.

It speaks the same language as **Redis**, so Redis tools can talk to it too.

The project has two programs:

| Program | What it does |
|---|---|
| `zenitsu` | The **server**. It stores the data and answers commands. |
| `zenitsu-cli` | The **client**. You type commands into it, and it shows the answers. |

---

## 1. Build

You need:
- Linux
- CMake (version 3.13 or newer)
- A C++ compiler that supports C++23 (GCC 13+ or Clang 16+)

No other libraries are needed.

```sh
make
```

This creates two files:
- `build/zenitsu` (the server)
- `build/zenitsu-cli` (the client)

---

## 2. Run

Open **two terminals**.

**Terminal 1: start the server**
```sh
./build/zenitsu
```

**Terminal 2: start the client**
```sh
./build/zenitsu-cli
```

Now type commands:
```
127.0.0.1:6379> SET name Alice
OK
127.0.0.1:6379> GET name
"Alice"
127.0.0.1:6379> quit
```

---

## 3. Client tips

```sh
# Run a single command and exit
./build/zenitsu-cli GET name

# Connect to a different port
./build/zenitsu-cli -p 6380

# Print values without quotes (good for scripts)
./build/zenitsu-cli --raw GET name

# Send several commands from a file or a pipe
printf 'SET a 1\nINCR a\n' | ./build/zenitsu-cli
```

| Option | Meaning |
|---|---|
| `-h <host>` | Server address (default `127.0.0.1`) |
| `-p <port>` | Server port (default `6379`) |
| `-a <password>` | Log in after connecting |
| `-n <db>` | Choose a database number after connecting |
| `--raw` | Print plain values, with no quotes and no `(integer)` labels |
| `--help` | Show help |

To put a space inside a value, wrap it in quotes: `SET greeting "hello world"`.

---

## 4. Server options

```sh
./build/zenitsu --port 6380                          # use another port
./build/zenitsu --dir ./data --dbfilename dump.rdb   # load saved data from ./data/dump.rdb
./build/zenitsu --appendonly yes                     # log every write to disk (AOF)
./build/zenitsu --port 6380 --replicaof "127.0.0.1 6379"   # copy data from another server
```

---

## 5. What commands work?

| Group | Commands |
|---|---|
| Text values | `SET`, `GET`, `INCR`, `KEYS`, `TYPE` |
| Lists | `RPUSH`, `LPUSH`, `LRANGE`, `LLEN`, `LPOP`, `BLPOP` |
| Sorted sets | `ZADD`, `ZRANK`, `ZRANGE`, `ZCARD`, `ZSCORE`, `ZREM` |
| Streams | `XADD`, `XRANGE`, `XREAD` |
| Locations | `GEOADD`, `GEOPOS`, `GEODIST`, `GEOSEARCH` |
| Messages | `SUBSCRIBE`, `UNSUBSCRIBE`, `PUBLISH` |
| Transactions | `MULTI`, `EXEC`, `DISCARD`, `WATCH`, `UNWATCH` |
| Users | `AUTH`, `ACL WHOAMI`, `ACL GETUSER`, `ACL SETUSER` |
| Server | `PING`, `ECHO`, `INFO`, `CONFIG GET`, `QUIT` |
| Copies (replication) | `REPLCONF`, `PSYNC`, `WAIT` |

---

## 6. Test

```sh
make test
```

This starts a temporary server on port 6399, runs `test.sh` against it,
and then stops it. You can also test a server that is already running:

```sh
./test.sh 127.0.0.1 6379
```

---

## 7. How the code is organised

```
src/
├── server/               The zenitsu server
│   ├── main.cpp          Starts the server
│   ├── types.h           Small data structs used by the server
│   ├── network/          Accepts clients, reads commands, sends replies
│   ├── handler/          Runs each command (SET, GET, ...)
│   ├── store/            Keeps the data in memory
│   ├── persistence/      Reads saved data files (.rdb)
│   ├── replication/      Lets a server copy another server
│   └── utils/            Location maths, password hashing
├── client/               The zenitsu-cli program
│   ├── main.cpp          Starts the client
│   ├── app/              Options (flags like -h, -p) and Session (prompt / one-shot)
│   ├── input/            Tokenizer: splits a typed line into words
│   ├── handler/          ClientHandler: encode + send, receive + decode
│   ├── protocol/         Resp (RESP encode/decode) and Reply (one decoded answer)
│   ├── network/          Connection: raw bytes over TCP
│   └── output/           Formatter: turns an answer into text
├── common/               Code both programs use (Socket.h)
└── db/                   Data files only
    └── empty.rdb         An empty snapshot, built into the server at compile time

docs/                     Design document and bug list
```

**What happens to one command:**

1. You type `SET name Alice` in `zenitsu-cli`, as plain text.
2. The client turns it into the Redis format (RESP) and sends it to the server.
3. `server/network/` receives the bytes.
4. `server/handler/` sees that it is a `SET` command.
5. `server/store/` saves the value.
6. The server sends back `+OK`. The client decodes it and prints `OK`.

---

## 8. More documents

- [docs/DESIGNDOC.md](docs/DESIGNDOC.md) explains how everything works inside, with diagrams.
- [docs/BUGS.md](docs/BUGS.md) lists the known server bugs, with steps to reproduce them.

Every function has a short comment above it. In most editors (VS Code,
CLion, ...), hover over a function name to read it.
