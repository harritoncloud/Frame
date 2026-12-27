#pragma once
#include "session.h"
#include <condition_variable>
#include <map>
#include <set>

struct ClipFile {
    std::wstring path, game, name;
    uint64_t size = 0, time = 0;   // the time as Windows keeps it, in UTC
    int64_t milliseconds = 0;      // 0: unknown
    bool picture = false;
};

// PNG or JPEG, made smaller if it is wider than that. Null if it cannot be read.
std::shared_ptr<Picture> readPicture(const std::wstring& path, int maxWidth);

// The clips on disk and their previews, which Explorer gets, too. Reading happens on threads of its own.
class Library {
public:
    using List = std::shared_ptr<const std::vector<ClipFile>>;
    explicit Library(std::function<void()> changed);  // told from another thread
    ~Library();
    void open(const std::wstring& folder);            // reads the folder again
    List files();                                     // newest first
    // The preview, or null while it is being made. Asking for it puts it at the front of the queue.
    std::shared_ptr<const Picture> preview(const ClipFile& file);
    void release();                                   // forgets the previews in memory
    void remove(const std::wstring& path);            // to the recycle bin

private:
    struct Preview {
        bool wanted = false, failed = false;
        std::shared_ptr<const Picture> picture;
    };
    void run();
    void list(const std::wstring& folder);
    std::wstring prepare(const ClipFile& file);       // the preview on disk, empty if there cannot be one
    std::shared_ptr<Picture> make(const ClipFile& file);
    void share(const ClipFile& file);
    std::function<void()> changed_;
    std::mutex lock_;
    std::condition_variable news_;
    std::wstring folder_;
    bool listWanted_ = false, stop_ = false;
    std::vector<std::wstring> removals_;
    List files_ = std::make_shared<std::vector<ClipFile>>();
    std::map<std::wstring, Preview> previews_;
    std::vector<ClipFile> queue_, unshared_;
    std::set<std::wstring> making_;                   // previews that are being made
    std::condition_variable made_;
    std::map<std::wstring, bool> shared_;             // those for Explorer, and whether it has got them
    std::vector<std::thread> threads_;
};
