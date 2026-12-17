// cover_art.cpp  --  see cover_art.hpp.
#include "cover_art.hpp"

#include <windows.h>
#include <wtypes.h>
#include <propkey.h>
#include <propsys.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwchar>

namespace fm {
namespace {

using Microsoft::WRL::ComPtr;

constexpr int kMaxSide = 192;          // the biggest picture kept; the card draws it much smaller
constexpr size_t kMaxArt = 16u << 20;  // biggest encoded picture read

// Converts the decoder's first frame to RGBA, scaled down to fit kMaxSide.
bool decode_frame(IWICImagingFactory* f, IWICBitmapDecoder* dec, std::shared_ptr<const CoverImage>& out)
{
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> conv;
    ComPtr<IWICBitmapScaler> scaler;
    UINT w = 0, h = 0;
    if (!dec || FAILED(dec->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || !w || !h) return false;
    if (FAILED(f->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeCustom)))
        return false;
    IWICBitmapSource* src = conv.Get();
    int ow = (int)w, oh = (int)h;
    if (w > (UINT)kMaxSide || h > (UINT)kMaxSide) {
        const double k = (double)kMaxSide / (double)std::max(w, h);
        ow = std::max(1, (int)(w * k + 0.5));
        oh = std::max(1, (int)(h * k + 0.5));
        if (FAILED(f->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(conv.Get(), (UINT)ow, (UINT)oh, WICBitmapInterpolationModeHighQualityCubic)))
            return false;
        src = scaler.Get();
    }
    auto img = std::make_shared<CoverImage>();
    img->w = ow;
    img->h = oh;
    img->rgba.assign((size_t)ow * (size_t)oh * 4, 0);
    if (FAILED(src->CopyPixels(nullptr, (UINT)ow * 4, (UINT)img->rgba.size(), img->rgba.data()))) return false;
    out = std::move(img);
    return true;
}

bool decode_file(IWICImagingFactory* f, const std::wstring& path, std::shared_ptr<const CoverImage>& out)
{
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)))
        return false;
    return decode_frame(f, dec.Get(), out);
}

bool decode_memory(IWICImagingFactory* f, const std::vector<uint8_t>& bytes, std::shared_ptr<const CoverImage>& out)
{
    if (bytes.empty() || bytes.size() > kMaxArt) return false;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(f->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), (DWORD)bytes.size())))
        return false;
    if (FAILED(f->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec))) return false;
    return decode_frame(f, dec.Get(), out);
}

// The cover picture Explorer shows for the file: its tags' cover art (MP3, FLAC, MP4, …).
bool shell_picture(const std::wstring& path, std::vector<uint8_t>& bytes)
{
    bytes.clear();
    ComPtr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&store)))) return false;
    PROPVARIANT pv;
    PropVariantInit(&pv);
    bool ok = false;
    if (SUCCEEDED(store->GetValue(PKEY_ThumbnailStream, &pv)) && pv.vt == VT_STREAM && pv.pStream) {
        STATSTG st{};
        if (SUCCEEDED(pv.pStream->Stat(&st, STATFLAG_NONAME)) && st.cbSize.QuadPart > 0 &&
            (unsigned long long)st.cbSize.QuadPart <= kMaxArt) {
            bytes.resize((size_t)st.cbSize.QuadPart);
            LARGE_INTEGER zero{};
            pv.pStream->Seek(zero, STREAM_SEEK_SET, nullptr);
            ULONG got = 0;
            if (SUCCEEDED(pv.pStream->Read(bytes.data(), (ULONG)bytes.size(), &got))) {
                bytes.resize(got);
                ok = !bytes.empty();
            } else {
                bytes.clear();
            }
        }
    }
    PropVariantClear(&pv);
    return ok;
}

// A picture next to the song: cover.jpg / folder.png / front.jpg / …
bool folder_picture(const std::wstring& file, std::wstring& out)
{
    const size_t slash = file.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return false;
    const std::wstring dir = file.substr(0, slash + 1);
    static const wchar_t* const names[] = {L"cover.jpg",  L"cover.jpeg",  L"cover.png",        L"folder.jpg",
                                           L"folder.jpeg", L"folder.png", L"front.jpg",       L"front.png",
                                           L"albumart.jpg", L"albumartsmall.jpg"};
    for (const wchar_t* n : names) {
        const std::wstring p = dir + n;
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) {
            out = p;
            return true;
        }
    }
    return false;
}

} // namespace

void CoverArt::start(LogFn log)
{
    stop();
    log_ = log;
    quit_ = false;
    thread_ = std::thread([this] { worker(); });
}

void CoverArt::stop()
{
    if (!thread_.joinable()) return;
    {
        std::lock_guard<std::mutex> lk(mu_);
        quit_ = true;
    }
    cv_.notify_all();
    thread_.join();
    std::lock_guard<std::mutex> lk(mu_);
    quit_ = false;
    pending_ = in_flight_ = false;
    want_key_.clear();
    image_.reset();
    done_key_.clear();
    mem_.clear();
}

bool CoverArt::load(const Request& r, std::shared_ptr<const CoverImage>& out)
{
    out.reset();
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    {
        ComPtr<IWICImagingFactory> f;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) {
            if (r.art && !r.art->empty()) ok = decode_memory(f.Get(), *r.art, out);
            if (!ok && !r.file.empty()) {
                std::wstring pic;
                if (folder_picture(r.file, pic)) ok = decode_file(f.Get(), pic, out);
                if (!ok) {
                    std::vector<uint8_t> bytes;
                    if (shell_picture(r.file, bytes)) ok = decode_memory(f.Get(), bytes, out);
                }
            }
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return ok;
}

void CoverArt::worker()
{
    for (;;) {
        Request r;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [&] { return quit_ || pending_; });
            if (quit_) break;
            r = want_;
            pending_ = false;
            in_flight_ = true;
        }
        std::shared_ptr<const CoverImage> img;
        bool ok = false;
        if (auto it = mem_.find(r.key); it != mem_.end()) {
            img = it->second;
            ok = img != nullptr;
        } else {
            ok = load(r, img);
            if (log_) {
                if (ok && img)
                    log_("cover: %dx%d for %s", img->w, img->h, r.what.empty() ? r.key.c_str() : r.what.c_str());
                else
                    log_("cover: no picture for %s", r.what.empty() ? r.key.c_str() : r.what.c_str());
            }
        }
        {
            std::lock_guard<std::mutex> lk(mu_);
            in_flight_ = false;
            if (want_key_ == r.key) {
                image_ = img;
                done_key_ = r.key;
            }
            if (ok && img) {
                mem_[r.key] = img;
                if (mem_.size() > 8) mem_.clear();
            }
        }
    }
}

std::shared_ptr<const CoverImage> CoverArt::tick(const std::string& key, const std::wstring& file,
                                                 const std::shared_ptr<const std::vector<uint8_t>>& art,
                                                 const std::string& what)
{
    if (key.empty()) return {};
    std::shared_ptr<const CoverImage> img;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (key != want_key_) {
            want_key_ = key;
            want_ = Request{key, file, art, what};
            image_.reset();
            done_key_.clear();
            pending_ = true;
            cv_.notify_one();
        }
        if (done_key_ == key) img = image_;   // null = loaded, the song has none
    }
    return img;
}

} // namespace fm
