#include <TiltedOnlinePCH.h>
#include <Games/CampaignCheckpointFile.h>
#include <Games/TES.h>
#include <VersionDb.h>
#include <cryptopp/sha.h>
#include <shlobj.h>
#include <array>
#include <cstring>

namespace CampaignCheckpointFile
{
std::filesystem::path Path(const uint64_t* data) noexcept
{
    try
    {
        // SKSE 2.2.8 Hooks_SaveLoad.cpp: the resolved native save name.
        if (!data) return {};
        const auto* name=reinterpret_cast<const char*>(data[0xBB0/8]);
        if (!name||!*name) return {};
        std::filesystem::path file(name);
        if (file.has_root_path()||file.has_parent_path()||file.filename()!=file||file=="."||file=="..") return {};
        if (_stricmp(file.extension().string().c_str(),".ess")!=0) file+=".ess";
        // Ask the same save-data utility as Skyrim. It accounts for the
        // effective save settings and the native name without guessing a
        // location under Documents (including MO2 profile-local saves).
        auto& db=VersionDb::Get();
        using GetUtility=void*();
        using PreparePath=int(void*,const char*,char*,bool,bool);
        const auto get=reinterpret_cast<GetUtility*>(db.FindAddressById(109278));
        auto* utility=get?get():nullptr;
        if (utility)
        {
            auto** table=*reinterpret_cast<void***>(utility);
            if (table && table==reinterpret_cast<void**>(db.FindAddressById(255912)) && table[2])
            {
                std::array<char,MAX_PATH> path{};
                auto* prepare=reinterpret_cast<PreparePath*>(table[2]);
                const auto filename=file.string();
                if (!prepare(utility,filename.c_str(),path.data(),false,false) && path.back()==0)
                {
                    std::filesystem::path native(path.data());
                    if (native.is_absolute() && _stricmp(native.filename().string().c_str(),filename.c_str())==0)
                        return native;
                }
            }
        }
        char documents[MAX_PATH]{};
        if (FAILED(SHGetFolderPathA(nullptr,CSIDL_MYDOCUMENTS,nullptr,SHGFP_TYPE_CURRENT,documents))) return {};
        std::filesystem::path local="Saves";
        if (auto* settings=INISettingCollection::Get())
            if (auto* value=settings->GetSetting("sLocalSavePath:General");value&&value->data)
                local=reinterpret_cast<const char*>(value->data);
        if (local.empty()||local.has_root_path()) return {};
        return std::filesystem::path(documents)/"My Games"/"Skyrim Special Edition"/local/file;
    }
    catch (...) {return {};}
}
std::optional<std::string> Digest(const std::filesystem::path& path) noexcept
{
    try
    {
        if (path.empty()) return {};
        const auto handle=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
        if (handle==INVALID_HANDLE_VALUE) return {};
        struct Close { HANDLE file; ~Close(){CloseHandle(file);} } file{handle};
        BY_HANDLE_FILE_INFORMATION before{};
        if (!GetFileInformationByHandle(handle,&before) || (before.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)) return {};
        const uint64_t size=(uint64_t{before.nFileSizeHigh}<<32)|before.nFileSizeLow;
        if (size<13) return {};
        std::array<char,65536> data{};
        CryptoPP::SHA256 hash;
        uint64_t read{};
        for (;;)
        {
            DWORD n{};
            if (!ReadFile(handle,data.data(),static_cast<DWORD>(data.size()),&n,nullptr)) return {};
            if (!n) break;
            if (!read&&(n<13||std::memcmp(data.data(),"TESV_SAVEGAME",13)!=0)) return {};
            hash.Update(reinterpret_cast<const CryptoPP::byte*>(data.data()),static_cast<size_t>(n));
            read+=n;
        }
        BY_HANDLE_FILE_INFORMATION after{};
        if (read!=size || !GetFileInformationByHandle(handle,&after) ||
            before.nFileSizeHigh!=after.nFileSizeHigh || before.nFileSizeLow!=after.nFileSizeLow ||
            CompareFileTime(&before.ftLastWriteTime,&after.ftLastWriteTime)!=0) return {};
        std::array<CryptoPP::byte,CryptoPP::SHA256::DIGESTSIZE> digest{};
        hash.Final(digest.data());
        std::string out;constexpr char hex[]="0123456789abcdef";
        for (auto c:digest) {out+=hex[c>>4];out+=hex[c&15];}
        return out;
    }
    catch (...) {return {};}
}
}
