#pragma once
#include "common.h"

struct Picture;

// Small services around Windows itself.
bool runTool(const std::wstring& program, const std::wstring& arguments, DWORD patience);  // hidden, at low priority
bool elevated();
// Opens a file, folder or program with the user's ordinary rights, even if this program has more.
bool openAsUser(const std::wstring& target, const std::wstring& arguments = {});
void showInFolder(const std::wstring& file);
bool chooseFolder(HWND owner, std::wstring& folder);
bool choosePicture(HWND owner, std::wstring& path);  // where one shall be saved. Begins with the path that is given
bool recycle(const std::wstring& file);
void setAutostart(bool on);
bool takesPictures(DWORD process);  // it is a program for screenshots
uint64_t versionOf(const std::wstring& program);  // greater for the newer one, 0 if it tells nothing
std::vector<RECT> windowsOn(const RECT& monitor);  // what can be seen of other programs' windows there, from the top, counted from its corner
bool copyPicture(HWND owner, const Picture& picture, const Bytes& png);  // to the clipboard. Nothing of the picture may be transparent, that is what the PNG is for

// The previews that Explorer shows. Windows cannot make them for HEVC and AV1 by itself, but it keeps and shows those that it is given.
// They stay when the file gets another name, and go when somebody cleans up the disk.
bool hasPreview(const std::wstring& file);
bool givePreview(const std::wstring& file, const std::wstring& picture);

// Explorer holds many keys with Win. It does not take those whose letter stands in a value of the registry, whatever other
// keys go with it, but it looks at that only when it starts.
bool leaveToOthers(wchar_t letter, bool on, bool* changed = nullptr, const wchar_t* place = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced");
// Ends a program and starts it again, as installers do. What is done in between finds it gone.
bool restartProgram(DWORD process, const std::function<void()>& between);
bool restartExplorer(const std::function<void()>& between);  // its open folders come back

// While the hotkeys rest, all that is pressed comes to the window of this program as ordinary keys, even what Windows or
// somebody else has registered. That is only so as long as the window is in front. What is typed elsewhere stays there.
bool restHotkeys(bool on);

// Counting the frames of a game needs a Windows permission. Members of the group
// "Performance Log Users" have it, so nothing has to run as administrator for long.
std::wstring currentUser();                      // the security identifier as text
bool grantFrameCounting(const std::wstring& user);  // needs administrator rights
bool mayCountFrames();                              // is a member, though Windows looks at that only when somebody signs in
bool startElevated(HWND owner, const std::wstring& arguments);
