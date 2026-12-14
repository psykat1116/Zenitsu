/**
 * @file main.cpp
 * @brief Entry point of the Zenitsu server.
 *
 * Reads command-line flags, prepares the AOF files, connects to a master
 * (when started as a replica), then builds the parts and starts the server:
 * RDB -> DataStore -> CommandHandler -> ZenitsuServer.
 */
#include <string>
#include <random>
#include <chrono>
#include <sstream>
#include <iomanip>
#include <fstream>
#include <iostream>
#include <climits>
#include <unistd.h>
#include <filesystem>

#include "server/persistence/RDB.h"
#include "server/network/Server.h"
#include "server/store/DataStore.h"
#include "server/handler/CommandHandler.h"
#include "server/replication/Replication.h"

using namespace std;
namespace fs = std::filesystem;

/**
 * @brief Makes a random, time-based unique ID (UUID v7 style).
 *
 * Used as this server's replication ID.
 *
 * @return An ID like "0190a1b2-c3d4-7e5f-8a9b-0c1d2e3f4a5b".
 */
static string generate_unique_id()
{
  static random_device rd;
  static mt19937_64 gen(rd());
  uniform_int_distribution<uint64_t> dis;

  auto now = chrono::system_clock::now().time_since_epoch();
  uint64_t ms = chrono::duration_cast<chrono::milliseconds>(now).count();
  uint64_t r1 = dis(gen), r2 = dis(gen);

  uint8_t bytes[16];
  bytes[0] = (ms >> 40) & 0xFF;
  bytes[1] = (ms >> 32) & 0xFF;
  bytes[2] = (ms >> 24) & 0xFF;
  bytes[3] = (ms >> 16) & 0xFF;
  bytes[4] = (ms >> 8) & 0xFF;
  bytes[5] = ms & 0xFF;
  bytes[6] = ((r1 >> 48) & 0x0F) | 0x70;
  bytes[7] = (r1 >> 40) & 0xFF;
  bytes[8] = ((r2 >> 56) & 0x3F) | 0x80;
  bytes[9] = (r2 >> 48) & 0xFF;
  bytes[10] = (r2 >> 40) & 0xFF;
  bytes[11] = (r2 >> 32) & 0xFF;
  bytes[12] = (r2 >> 24) & 0xFF;
  bytes[13] = (r2 >> 16) & 0xFF;
  bytes[14] = (r2 >> 8) & 0xFF;
  bytes[15] = r2 & 0xFF;

  stringstream ss;
  ss << hex << setfill('0');
  for (int i = 0; i < 16; ++i)
  {
    ss << setw(2) << static_cast<int>(bytes[i]);
    if (i == 3 || i == 5 || i == 7 || i == 9)
      ss << "-";
  }

  return ss.str();
}

/**
 * @brief Starts the Zenitsu server.
 *
 * Flags:
 * - `--port <n>`                 Port to listen on (default 6379).
 * - `--dir <path>`               Folder for the RDB and AOF files (default: current folder).
 * - `--dbfilename <name>`        RDB file name (default dump.rdb).
 * - `--appendonly yes|no`        Turn the AOF log on or off.
 * - `--appenddirname <name>`     AOF folder name inside `--dir`.
 * - `--appendfilename <name>`    AOF base file name.
 * - `--appendfsync <mode>`       AOF fsync mode.
 * - `--replicaof "<host> <port>"` Start as a replica of that master.
 *
 * @param argc Number of command-line arguments.
 * @param argv Command-line arguments.
 * @return 0 on normal exit, 1 if the server could not start.
 */
int main(int argc, char **argv)
{
  cout << unitbuf;
  cerr << unitbuf;

  string master_host;
  bool is_master = true;
  int port = 6379, master_port = -1;
  string server_id = generate_unique_id();

  char cwd_buf[PATH_MAX];
  string rdb_file_name = "dump.rdb";
  string rdb_file_path = getcwd(cwd_buf, sizeof(cwd_buf)) ? string(cwd_buf) : "/tmp/zenitsu-files";

  AppendFile aof_config;
  aof_config.dir = rdb_file_path;

  for (int i = 1; i < argc; i++)
  {
    if (string(argv[i]) == "--port" && i + 1 < argc)
      port = atoi(argv[++i]);
    else if (string(argv[i]) == "--dbfilename" && i + 1 < argc)
      rdb_file_name = argv[++i];
    else if (string(argv[i]) == "--appendonly" && i + 1 < argc)
      aof_config.appendonly = argv[++i];
    else if (string(argv[i]) == "--appenddirname" && i + 1 < argc)
      aof_config.appenddirname = argv[++i];
    else if (string(argv[i]) == "--appendfilename" && i + 1 < argc)
      aof_config.appendfilename = argv[++i];
    else if (string(argv[i]) == "--appendfsync" && i + 1 < argc)
      aof_config.appendfsync = argv[++i];
    else if (string(argv[i]) == "--dir" && i + 1 < argc)
    {
      rdb_file_path = argv[++i];
      aof_config.dir = rdb_file_path;
    }
    else if (string(argv[i]) == "--replicaof" && i + 1 < argc)
    {
      is_master = false;
      istringstream iss(argv[++i]);
      iss >> master_host >> master_port;
    }
  }

  if (aof_config.appendonly == "yes")
  {
    fs::path aof_dir = fs::path(aof_config.dir) / aof_config.appenddirname;
    fs::path manifest_path = (aof_dir / aof_config.appendfilename).concat(".manifest");

    if (fs::exists(manifest_path))
    {
      aof_config.manifestfile = manifest_path.string();
    }
    else
    {
      fs::create_directories(aof_dir);

      fs::path aof_file = (aof_dir / aof_config.appendfilename).concat(".1.incr.aof");
      ofstream file(aof_file);
      if (file.is_open())
        file.close();

      ofstream mfile(manifest_path, ios::trunc);
      aof_config.manifestfile = manifest_path.string();
      string line = "file " + aof_config.appendfilename + ".1.incr.aof seq 1 type i";
      mfile.write(line.c_str(), line.size());
      if (mfile.is_open())
        mfile.close();
    }
  }

  int master_fd = -1;
  Replication repl(master_host, master_port, port);
  if (!is_master)
  {
    master_fd = repl.connect_to_master();
    if (master_fd < 0)
      return 1;
  }

  RDB rdb(rdb_file_path, rdb_file_name);
  DataStore store(rdb);
  CommandHandler handler(store, rdb, server_id, is_master);
  handler.SetAOFConfig(aof_config);
  handler.ReplayAOF();

  ZenitsuServer server(handler, master_fd);
  if (!server.Start(port))
  {
    cerr << "Failed to start server on port " << port << "\n";
    return 1;
  }

  server.Run();
  return 0;
}
