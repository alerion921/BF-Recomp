#pragma once

// The game's files without the launcher: what is there, what is missing, and putting it in place from a disc image,
// an extracted folder, Xbox 360 packages or archives of those. The folders are the launcher's (Games\bfbc2: files,
// dlc, title-update, userdata), so both work on the same installation.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace bfbc2::install {

struct Layout {
  std::filesystem::path root;     // Games\bfbc2: the folder over the program's "app", else the program's own
  std::filesystem::path files;    // the disc's files
  std::filesystem::path dlc;      // unpacked packs, and title updates beside them
  std::filesystem::path updates;
  std::filesystem::path maps;     // map packs (bfbc2_map_packs.h)
  std::filesystem::path user;     // the user data the game runs with
};
Layout DefaultLayout();
void SetLayout(Layout layout);
const Layout& GetLayout();

// The disc's three programs are there and are the ones this build was made from.
bool GameInstalled(const std::filesystem::path& files);

struct Part {
  enum Id { kGame, kUpdate3, kTitleUpdate, kPlugin, kUpdate2, kUpdate1, kVip, kMaps, kParts } id;
  enum State { kMissing, kWrong, kInstalled, kIncluded } state = kMissing;
  bool required = false;       // to play at all (the disc), or online (the rest of them)
  const char* name;
  const char* about;           // what it brings
  const char* source;          // what to look for
  std::string detail;          // what is wrong, or where it is
};
// Read again when something was installed. Cheap enough for the UI thread.
const std::vector<Part>& Overview(bool refresh = false);
bool ReadyOnline();

enum class Pick { kDisc, kFiles, kFolder, kKey };
// The system's own dialog on a thread of its own; what is chosen is installed.
void Browse(Pick pick, void* window);
bool Install(std::vector<std::filesystem::path> sources);
// Whose console.key is picked next (kKey); it is used when this one plays.
void KeyFor(const std::string& name);
// A console.key that was picked (kKey): 1 it is used from the next start, -1 it could not be used, 0 nothing new.
int KeyTaken();
void Cancel();
// Takes the installed map packs away again. False when the game has one of their files open.
bool RemoveMapPacks();

struct Progress {
  bool running = false, picking = false;
  bool finished = false, failed = false;
  bool restart = false;     // something the running game has not loaded was installed
  bool game = false;        // the disc's files were installed
  double part = -1;         // 0 to 1, or -1: not known
  std::string text;         // what it does now
  std::string result;       // how it ended
  uint32_t version = 0;     // counted at each end
};
Progress GetProgress();

// The program that built this game on the player's PC (bfbc2_starter.cpp) and started it, if one did. OpenStarter
// shows its page, to build updates in.
bool HasStarter();
bool OpenStarter();

// The licences and links that the launcher makes before each start.
void PrepareUserData();

// A dedicated server's own user data: the same content by links, without the saves and the online plugin.
bool PrepareServerData(const std::filesystem::path& user);

// The disc has the campaign's saves under a profile id; this is the one to play with: the newest save's, else one made
// from the name (as the launcher makes it).
std::string ProfileIdFor(const std::string& name);

// The one who plays from now on. PS Restored knows a player by the name, the profile id and console.key together, and
// lets nobody in with one of them changed. So each name keeps an id and a key of its own (players.txt beside the user
// data, plugins\\454108A8\\keys): a new name starts as on a new PC, and an earlier one finds its own again. The newest
// save goes along. given_id: the id that the launcher gave for this name. The id to play with is returned.
std::string UsePlayer(const std::string& name, const std::string& given_id);
// The names that were used here, the present one first.
std::vector<std::string> KnownPlayers();
std::string CleanPlayerName(std::string_view name);
// Whether this name has a key of its own here: then PS Restored may know it already.
bool HasKey(const std::string& name);
// Ends the game and starts it again, also when something in it does not end.
bool Restart(void (*on_started)(uint32_t) = nullptr);
// At the very start of a program that Restart started: waits until the one before is gone.
void WaitForThatBefore();
// The console.key files of other installations on this PC that may be this name's, looked for on a thread of its own.
struct FoundKey {
  std::filesystem::path file;
  std::string folder;        // the installation, to show
  std::string day;           // since when the key is there: "21.12.2026"
  bool named = false;        // that installation says that it is the name's
  bool refused = false;      // PS Restored refused it for this name before
  bool better = false;       // more likely the one that the name was first used with than the one that is here
  int64_t time = 0;
};
// True when the search for this name's keys is done, with what was found, the likeliest first. Starts it when needed.
bool FindKeys(const std::string& name, std::vector<FoundKey>& found);
// PS Restored let nobody in with the present player's key: it is remembered, so that others are tried before it.
void KeyRefused(const std::string& name);
// Takes one of them, as KeyFor and a picked file do (KeyTaken).
void TakeFoundKey(const std::string& name, const std::filesystem::path& file);
// Takes a name that is not the present one off the list. Its key and its save go to save-backups\\names.
bool ForgetPlayer(const std::string& name);

// The name that was chosen in the game (player.txt beside the user data). It counts until the launcher gives another
// one than it gave then.
std::string ChosenName(const std::string& given);
bool ChooseName(const std::string& name, const std::string& given);

}  // namespace bfbc2::install
