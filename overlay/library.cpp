#include "library.h"
#include "engine.h"
#include "shell.h"
#include <wincodec.h>
#include <ranges>

namespace {

constexpr int kPreviewWidth = 640;

std::wstring previewFolder() {
    static const std::wstring folder = [] {
        std::wstring path = dataFolder() + L"\\thumbs";
        makeFolder(path);
        return path;
    }();
    return folder;
}

// A changed file gets a new preview, because its size and date are part of the name.
std::wstring previewName(const ClipFile& f) {
    uint64_t hash = 14695981039346656037ull;
    auto add = [&](uint64_t v) { for (int i = 0; i < 8; i++, v >>= 8) hash = (hash ^ (v & 255)) * 1099511628211ull; };
    for (wchar_t c : f.path) add(towlower(c));
    add(f.size);
    add(f.time);
    return textf(L"%016llx.jpg", hash);
}

// Previews of clips that are no longer there.
void dropOldPreviews(const std::vector<ClipFile>& clips) {
    std::set<std::wstring> wanted;
    for (auto& f : clips) wanted.insert(previewName(f));
    WIN32_FIND_DATAW data;
    HANDLE search = FindFirstFileExW((previewFolder() + L"\\*.jpg").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        if (!wanted.count(data.cFileName)) DeleteFileW((previewFolder() + L"\\" + data.cFileName).c_str());
    } while (FindNextFileW(search, &data));
    FindClose(search);
}

bool endsWith(const std::wstring& text, const wchar_t* end) {
    size_t n = wcslen(end);
    return text.size() >= n && !_wcsicmp(text.c_str() + text.size() - n, end);
}

}  // namespace

std::shared_ptr<Picture> readPicture(const std::wstring& path, int maxWidth) {
    try {
        ComPtr<IWICImagingFactory> factory;
        check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)), "image support");
        ComPtr<IWICBitmapDecoder> decoder;
        check(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder), "image file");
        ComPtr<IWICBitmapFrameDecode> frame;
        check(decoder->GetFrame(0, &frame), "image file");
        UINT w = 0, h = 0;
        check(frame->GetSize(&w, &h), "image file");
        if (!w || !h) return nullptr;
        ComPtr<IWICBitmapSource> source = frame;
        if (w > (UINT)maxWidth) {
            ComPtr<IWICBitmapScaler> scaler;
            check(factory->CreateBitmapScaler(&scaler), "image");
            h = std::max(1u, h * maxWidth / w);
            w = maxWidth;
            check(scaler->Initialize(frame.Get(), w, h, WICBitmapInterpolationModeFant), "image");
            source = scaler;
        }
        ComPtr<IWICFormatConverter> plain;
        check(factory->CreateFormatConverter(&plain), "image");
        check(plain->Initialize(source.Get(), GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom), "image");
        auto picture = std::make_shared<Picture>();
        picture->width = w;
        picture->height = h;
        picture->pixels.resize(size_t(w) * h);
        check(plain->CopyPixels(nullptr, w * 4, w * h * 4, (BYTE*)picture->pixels.data()), "image");
        return picture;
    } catch (const Failure&) { return nullptr; }
}

Library::Library(std::function<void()> changed) : changed_(std::move(changed)) {
    for (int i = 0; i < 2; i++) threads_.emplace_back([this] { run(); });
}

Library::~Library() {
    {
        std::lock_guard guard(lock_);
        stop_ = true;
        news_.notify_all();
    }
    for (auto& t : threads_) t.join();
}

void Library::open(const std::wstring& folder) {
    std::lock_guard guard(lock_);
    folder_ = folder;
    listWanted_ = true;
    news_.notify_one();
}

Library::List Library::files() {
    std::lock_guard guard(lock_);
    return files_;
}

std::shared_ptr<const Picture> Library::preview(const ClipFile& file) {
    std::lock_guard guard(lock_);
    auto& p = previews_[file.path];
    if (!p.picture && !p.failed && !p.wanted) {
        p.wanted = true;
        queue_.push_back(file);
        news_.notify_one();
    }
    return p.picture;
}

void Library::release() {
    std::lock_guard guard(lock_);
    queue_.clear();
    previews_.clear();
}

void Library::remove(const std::wstring& path) {
    std::lock_guard guard(lock_);
    removals_.push_back(path);
    news_.notify_one();
}

void Library::run() {
    ComThread com;
    SetThreadDescription(GetCurrentThread(), L"Frame library");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    while (true) {
        std::wstring folder, removal;
        ClipFile file;
        bool listing = false, sharing = false;
        {
            std::unique_lock guard(lock_);
            news_.wait(guard, [&] { return stop_ || listWanted_ || !queue_.empty() || !removals_.empty() || !unshared_.empty(); });
            if (stop_) return;
            if (!removals_.empty()) {
                removal = removals_.back();
                removals_.pop_back();
                folder = folder_;
            } else if (listWanted_) {
                listWanted_ = false;
                listing = true;
                folder = folder_;
            } else {
                // Explorer can wait until the menu has everything.
                sharing = queue_.empty();
                auto& from = sharing ? unshared_ : queue_;
                file = std::move(from.back());
                from.pop_back();
            }
        }
        if (sharing) {
            share(file);
            continue;
        }
        if (!removal.empty()) {
            if (!recycle(removal)) logLine("not deleted: %s", utf8(removal).c_str());
            list(folder);
        } else if (listing) list(folder);
        else {
            auto picture = make(file);
            std::lock_guard guard(lock_);
            auto found = previews_.find(file.path);
            if (found != previews_.end()) {
                found->second.wanted = false;
                found->second.failed = !picture;
                found->second.picture = picture;
            }
        }
        changed_();
    }
}

void Library::list(const std::wstring& root) {
    std::vector<ClipFile> found;
    std::map<std::wstring, ClipFile> known;
    for (auto& f : *files()) known[f.path] = f;
    // The folder itself and the folders of single games in it.
    auto read = [&](const std::wstring& folder, const std::wstring& game, std::vector<std::wstring>* deeper) {
        WIN32_FIND_DATAW data;
        HANDLE search = FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (search == INVALID_HANDLE_VALUE) return;
        do {
            std::wstring name = data.cFileName;
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (deeper && name != L"." && name != L".." && !(data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)) deeper->push_back(name);
                continue;
            }
            bool picture = endsWith(name, L".png") || endsWith(name, L".jpg");
            if (!picture && !endsWith(name, L".mp4")) continue;
            ClipFile f;
            f.path = folder + L"\\" + name;
            f.name = name.substr(0, name.size() - 4);
            f.game = game;
            f.size = uint64_t(data.nFileSizeHigh) << 32 | data.nFileSizeLow;
            f.time = uint64_t(data.ftLastWriteTime.dwHighDateTime) << 32 | data.ftLastWriteTime.dwLowDateTime;
            f.picture = picture;
            if (!f.size) continue;
            auto old = known.find(f.path);
            if (old != known.end() && old->second.size == f.size && old->second.time == f.time) f.milliseconds = old->second.milliseconds;
            else if (!picture) f.milliseconds = mp4Duration(f.path);
            found.push_back(std::move(f));
        } while (FindNextFileW(search, &data));
        FindClose(search);
    };
    std::vector<std::wstring> games;
    read(root, L"", &games);
    for (auto& game : games) read(root + L"\\" + game, game, nullptr);
    std::sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.time > b.time; });
    // Once per start, before anybody can ask for a preview. A folder that is empty may be a drive that is not there.
    static std::once_flag tidied;
    if (!found.empty()) std::call_once(tidied, [&] { dropOldPreviews(found); });

    std::unique_lock guard(lock_);
    if (root != folder_) return;
    files_ = std::make_shared<std::vector<ClipFile>>(std::move(found));
    // A file that has changed since needs a new preview.
    std::set<std::wstring> same;
    for (auto& f : *files_) {
        auto old = known.find(f.path);
        if (old != known.end() && old->second.size == f.size && old->second.time == f.time) same.insert(f.path);
    }
    std::erase_if(previews_, [&](auto& p) { return !p.second.wanted && !same.count(p.first); });

    // If the latest one that Explorer has got is missing there, somebody has cleaned up, and it needs all of them again.
    const List clips = files_;
    auto given = [&](const ClipFile& f) { auto s = shared_.find(previewName(f)); return s != shared_.end() && s->second; };
    const auto last = std::ranges::find_if(*clips, given);
    if (last != clips->end()) {
        guard.unlock();
        const bool there = hasPreview(last->path);
        guard.lock();
        if (!there) std::erase_if(shared_, [](auto& s) { return s.second; });
    }
    for (auto& f : *clips | std::views::reverse) if (!f.picture && shared_.try_emplace(previewName(f), false).second) unshared_.push_back(f);  // the newest one is the first to go
    news_.notify_all();
}

std::shared_ptr<Picture> Library::make(const ClipFile& file) {
    if (!file.picture) return readPicture(prepare(file), kPreviewWidth);
    std::wstring kept = previewFolder() + L"\\" + previewName(file);
    if (auto picture = readPicture(kept, kPreviewWidth)) return picture;
    auto picture = readPicture(file.path, kPreviewWidth);
    if (picture) savePicture(*picture, kept, true);
    return picture;
}

void Library::share(const ClipFile& file) {
    if (!hasPreview(file.path)) {
        const std::wstring picture = prepare(file);
        if (picture.empty() || !givePreview(file.path, picture)) return logLine("no preview for Explorer: %s", utf8(file.path).c_str());
    }
    std::lock_guard guard(lock_);
    shared_[previewName(file)] = true;
}

std::wstring Library::prepare(const ClipFile& file) {
    const std::wstring name = previewName(file), kept = previewFolder() + L"\\" + name, fresh = kept + L".new.jpg";
    // The menu and Explorer may want the same one at the same time.
    std::unique_lock guard(lock_);
    made_.wait(guard, [&] { return !making_.count(name); });
    if (GetFileAttributesW(kept.c_str()) != INVALID_FILE_ATTRIBUTES) return kept;
    making_.insert(name);
    guard.unlock();
    // The key frame before the middle will do. This often runs in the middle of a game, and it is a tenth of the work.
    // Its time lies before the place that was asked for, and only "passthrough" lets it through.
    double at = file.milliseconds / 2000.0;
    runTool(appFolder() + L"\\ffmpeg.exe", textf(L"-v error -nostdin -threads 2 -skip_frame nokey -noaccurate_seek -ss %.3f -i \"", at) + file.path +
            textf(L"\" -map 0:v:0 -frames:v 1 -an -vf scale=%d:-2:flags=bilinear+accurate_rnd -fps_mode passthrough -q:v 4 -update 1 -y \"", kPreviewWidth) + fresh + L"\"", 20'000);
    const bool made = MoveFileExW(fresh.c_str(), kept.c_str(), MOVEFILE_REPLACE_EXISTING);
    guard.lock();
    making_.erase(name);
    made_.notify_all();
    return made ? kept : L"";
}
