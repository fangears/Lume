#include "FileRename.h"
#include "Services/DesktopService.h"
#include "Services/SafeText.h"
#include <commctrl.h>
#include <imm.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <string_view>

namespace lume {
namespace {
using Text=std::wstring_view;
constexpr wchar_t editorClass[]=L"Lume.FileRename";
constexpr wchar_t sessionProperty[]=L"Lume.FileRename.Session";
constexpr UINT focusChanged=WM_APP+1;

bool Equal(Text a,Text b) {
    return a.size()==b.size() && CompareStringOrdinal(a.data(),int(a.size()),b.data(),int(b.size()),TRUE)==CSTR_EQUAL;
}

bool Reserved(Text name) {
    auto stem=name.substr(0,name.find(L'.'));
    while (stem.ends_with(L' ')) stem.remove_suffix(1);
    if (stem.size()==4 && (Equal(stem.substr(0,3),L"COM") || Equal(stem.substr(0,3),L"LPT")))
        return Text(L"0123456789¹²³").find(stem[3])!=Text::npos;
    return Equal(stem,L"CON") || Equal(stem,L"AUX") || Equal(stem,L"NUL") || Equal(stem,L"PRN") ||
           Equal(stem,L"CONIN$") || Equal(stem,L"CONOUT$");
}

const wchar_t* Invalid(Text name) {
    if (name.empty()) return L"请输入新名称。";
    if (name.size()>255) return L"名称过长，请缩短到 255 个字符以内。";
    if (name.ends_with(L' ') || name.ends_with(L'.')) return L"名称不能以空格或句点结尾。";
    if (name.find_first_of(L"\\/:*?\"<>|")!=Text::npos || !text::Safe(name))
        return L"名称不能包含换行、控制字符或下列符号  \\ / : * ? \" < > |";
    if (Reserved(name)) return L"这是系统保留的名称，请换一个名称。";
    return nullptr;
}

const wchar_t* Failure(DWORD code) {
    switch (code) {
    case ERROR_ALREADY_EXISTS: case ERROR_FILE_EXISTS:return L"这里已有同名文件或文件夹，请换一个名称。";
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND:return L"原项目已移动或删除，请刷新后重试。";
    case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION:return L"文件正在使用，请关闭占用它的程序后重试。";
    case ERROR_ACCESS_DENIED: case ERROR_WRITE_PROTECT:return L"没有重命名权限，请检查文件和所在文件夹的权限。";
    case ERROR_FILENAME_EXCED_RANGE:return L"路径过长，请缩短文件名。";
    case ERROR_INVALID_NAME:return L"名称无效，请换一个名称。";
    default:return L"重命名失败，请检查文件是否可访问后再试。";
    }
}

std::wstring NativePath(const std::wstring& path) {
    if (path.size()<MAX_PATH || path.starts_with(L"\\\\?\\")) return path;
    if (path.starts_with(L"\\\\")) return L"\\\\?\\UNC\\"+path.substr(2);
    return L"\\\\?\\"+path;
}

struct File {
    HANDLE handle{INVALID_HANDLE_VALUE};
    BY_HANDLE_FILE_INFORMATION info{};
    ~File() {if (handle!=INVALID_HANDLE_VALUE) CloseHandle(handle);}
    DWORD Open(const std::wstring& path,bool writing) {
        // 编辑期间允许其他程序移动、修改或删除。实际提交时只锁定这一次改名。
        handle=CreateFileW(NativePath(path).c_str(),writing?DELETE:0,
            FILE_SHARE_READ|FILE_SHARE_WRITE|(writing?0:FILE_SHARE_DELETE),nullptr,OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        return handle!=INVALID_HANDLE_VALUE && GetFileInformationByHandle(handle,&info)?ERROR_SUCCESS:GetLastError();
    }
    bool Same(const File& other) const {
        return info.dwVolumeSerialNumber==other.info.dwVolumeSerialNumber &&
               info.nFileIndexHigh==other.info.nFileIndexHigh && info.nFileIndexLow==other.info.nFileIndexLow &&
               CompareFileTime(&info.ftCreationTime,&other.info.ftCreationTime)==0;
    }
    DWORD Rename(const std::wstring& target) const {
        const auto path=NativePath(target);
        if (path.size()>=32767) return ERROR_FILENAME_EXCED_RANGE;
        const DWORD length=static_cast<DWORD>(path.size()*sizeof(wchar_t));
        const DWORD size=sizeof(FILE_RENAME_INFO)+length;
        auto bytes=std::make_unique<BYTE[]>(size);
        auto* data=reinterpret_cast<FILE_RENAME_INFO*>(bytes.get());
        data->ReplaceIfExists=FALSE;
        data->RootDirectory=nullptr;
        data->FileNameLength=length;
        std::memcpy(data->FileName,path.c_str(),length+sizeof(wchar_t));
        return SetFileInformationByHandle(handle,FileRenameInfo,data,size)?ERROR_SUCCESS:GetLastError();
    }
};

struct Editor {
    HWND owner{},host{},edit{},hint{};
    RECT label{};
    int dpi{},selection{};
    HFONT font{};
    std::wstring path,folder,text,suffix,result;
    File source;
    const std::atomic_bool& canceled;
    std::atomic<HWND>* tracker{};
    bool composing{},closing{},warning{};
    ULONGLONG expires{};
    enum class Request { None,Enter,Blur } request{};

    Editor(HWND parent,const std::wstring& original,RECT area,int scale,const std::atomic_bool& cancel,
           std::atomic<HWND>* dialog=nullptr)
        :owner(parent),label(area),dpi(std::clamp(scale,72,768)),path(original),canceled(cancel),tracker(dialog) {}
    ~Editor() {
        closing=true;
        if (tracker) tracker->store(nullptr);
        if (host) DestroyWindow(host);
        if (font) DeleteObject(font);
        if (GetPropW(owner,sessionProperty)==this) RemovePropW(owner,sessionProperty);
    }
    bool Alive() const {
        return !closing && !canceled.load(std::memory_order_relaxed) && GetPropW(owner,sessionProperty)==this;
    }
    const wchar_t* Prepare() {
        const auto slash=path.find_last_of(L'\\');
        if (path.find(L'\0')!=path.npos || slash==path.npos || slash+1>=path.size() ||
            !(path.starts_with(L"\\\\") || (path.size()>3 && path[1]==L':' && path[2]==L'\\')))
            return L"无法识别原文件路径，请刷新后重试。";
        folder=path.substr(0,slash+1);
        text=path.substr(slash+1);
        if (const auto error=source.Open(path,false)) return Failure(error);
        const auto dot=text.rfind(L'.');
        const bool ext=!(source.info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) && dot!=text.npos && dot!=0;
        selection=static_cast<int>(ext?dot:text.size());
        if (ext) {
            const auto end=Text(text).substr(dot);
            if (Equal(end,L".lnk") || Equal(end,L".url") || Equal(end,L".appref-ms")) {
                suffix=end;
                text.resize(dot);
            }
        }
        return nullptr;
    }
    const wchar_t* Submit() {
        if (GetWindowTextLengthW(edit)>255) return Failure(ERROR_FILENAME_EXCED_RANGE);
        wchar_t buffer[256]{};
        GetWindowTextW(edit,buffer,256);
        std::wstring name=buffer;
        if (name==text) return nullptr;
        if (const auto* error=Invalid(name)) return error;
        name+=suffix;
        if (const auto* error=Invalid(name)) return error;
        auto target=folder+name;
        File current;
        if (const auto error=current.Open(path,true)) return Failure(error);
        if (!source.Same(current)) return L"原项目已被替换，未修改新项目。请刷新后重试。";
        if (!Alive()) return nullptr;
        // 只接受单个名称。最终改名和拒绝覆盖由系统在同一次调用中完成。
        if (const auto error=current.Rename(target)) return Failure(error);
        result=std::move(target);
        return nullptr;
    }
    int Px(int value) const {return MulDiv(value,dpi,96);}
    void SetFont();
    void Layout();
    void Notice(const wchar_t* message,bool terminal);
    void Run();
    static LRESULT CALLBACK Host(HWND,UINT,WPARAM,LPARAM);
    static LRESULT CALLBACK Input(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
};

void Editor::SetFont() {
    LOGFONTW face{};
    SystemParametersInfoW(SPI_GETICONTITLELOGFONT,sizeof(face),&face,0);
    face.lfHeight=-Px(13);
    if (const auto next=CreateFontIndirectW(&face)) {
        for (const auto control:{edit,hint}) SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE);
        if (font) DeleteObject(font);
        font=next;
    }
}

void Editor::Layout() {
    if (!edit || !hint) return;
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(MonitorFromRect(&label,MONITOR_DEFAULTTONEAREST),&info)) return;
    const auto& work=info.rcWork;
    wchar_t name[256]{};
    const int count=GetWindowTextW(edit,name,256);
    SIZE textSize{};
    if (const auto dc=GetDC(edit)) {
        const auto old=SelectObject(dc,font);
        GetTextExtentPoint32W(dc,name,count,&textSize);
        SelectObject(dc,old);
        ReleaseDC(edit,dc);
    }
    const int width=std::min<int>(work.right-work.left,std::max({int(label.right-label.left)+Px(4),
        std::min<int>(Px(320),textSize.cx+Px(22)),Px(warning?260:88)}));
    const int field=expires?0:std::max<int>(Px(24),label.bottom-label.top);
    const int height=std::min<int>(work.bottom-work.top,field+(warning?Px(44):0));
    const auto x=std::clamp((label.left+label.right-width)/2,work.left,work.right-width);
    const auto y=std::clamp(label.top,work.top,work.bottom-height);
    SetWindowPos(host,nullptr,x,y,width,height,SWP_NOACTIVATE|SWP_NOZORDER);
    RECT client{};
    GetClientRect(host,&client);
    const int line=std::max<int>(textSize.cy+2,Px(18));
    if (!expires) MoveWindow(edit,Px(3),std::max(0,(field-line)/2),std::max<int>(1,client.right-Px(6)),line,TRUE);
    if (warning) MoveWindow(hint,Px(4),field+Px(3),std::max<int>(1,client.right-Px(8)),Px(40),TRUE);
    InvalidateRect(host,nullptr,TRUE);
}

void Editor::Notice(const wchar_t* message,bool terminal) {
    warning=true;
    if (terminal) {
        expires=GetTickCount64()+2300;
        ShowWindow(edit,SW_HIDE);
    }
    SetWindowTextW(hint,message);
    Layout();
    ShowWindow(hint,SW_SHOWNA);
    if (terminal) ShowWindow(host,SW_SHOWNOACTIVATE);
}

LRESULT CALLBACK Editor::Host(HWND window,UINT message,WPARAM w,LPARAM l) {
    auto* self=reinterpret_cast<Editor*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if (message==WM_NCCREATE) {
        self=static_cast<Editor*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->host=window;
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(window,message,w,l);
    switch (message) {
    case WM_COMMAND:
        if (HIWORD(w)==EN_CHANGE && reinterpret_cast<HWND>(l)==self->edit && !self->expires) {
            if (self->warning) ShowWindow(self->hint,SW_HIDE);
            self->warning=false;
            self->Layout();
        }
        break;
    case WM_CTLCOLORSTATIC: {
        const auto dc=reinterpret_cast<HDC>(w);
        SetTextColor(dc,GetSysColor(COLOR_WINDOWTEXT));
        SetBkColor(dc,GetSysColor(COLOR_WINDOW));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    }
    case WM_DPICHANGED:
        self->dpi=std::clamp<int>(LOWORD(w),72,768);
        self->SetFont();
        self->Layout();
        return 0;
    case focusChanged:
        if (!self->expires && GetFocus()!=self->edit) self->request=Request::Blur;
        return 0;
    case WM_CLOSE:self->closing=true;return 0;
    case WM_NCDESTROY:
        self->closing=true;
        self->host=nullptr;
        SetWindowLongPtrW(window,GWLP_USERDATA,0);
        break;
    }
    return DefWindowProcW(window,message,w,l);
}

LRESULT CALLBACK Editor::Input(HWND window,UINT message,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
    auto& self=*reinterpret_cast<Editor*>(data);
    switch (message) {
    case WM_IME_STARTCOMPOSITION:self.composing=true;break;
    case WM_IME_ENDCOMPOSITION:self.composing=false;break;
    case WM_KEYDOWN:
        if (w==VK_RETURN || w==VK_ESCAPE) {
            // 中文组词中的回车和退出键属于输入法。按住上屏键也不能顺带提交文件名。
            bool composing=self.composing;
            if (const auto context=ImmGetContext(window)) {
                composing|=ImmGetCompositionStringW(context,GCS_COMPSTR,nullptr,0)>0;
                ImmReleaseContext(window,context);
            }
            if (composing) break;
            if (!(l&(1L<<30))) {
                if (w==VK_RETURN) self.request=Request::Enter;
                else self.closing=true;
            }
            return 0;
        }
        if (w=='A' && (GetKeyState(VK_CONTROL)&0x8000)) {
            SendMessageW(window,EM_SETSEL,0,-1);
            return 0;
        }
        break;
    case WM_CHAR:if (w==VK_RETURN || w==VK_ESCAPE || w==1) return 0;break;
    case WM_KILLFOCUS:
        if (!self.closing && !self.expires) PostMessageW(self.host,focusChanged,0,0);
        break;
    case WM_NCDESTROY:
        self.closing=true;
        self.edit=nullptr;
        RemoveWindowSubclass(window,Input,id);
        break;
    }
    return DefSubclassProc(window,message,w,l);
}

void Editor::Run() {
    DWORD pid{};
    if (canceled.load() || !GetWindowThreadProcessId(owner,&pid) || pid!=GetCurrentProcessId() ||
        GetPropW(owner,sessionProperty) || !SetPropW(owner,sessionProperty,this)) return;
    const auto* problem=Prepare();
    if (!Alive()) return;
    const auto instance=GetModuleHandleW(nullptr);
    WNDCLASSW type{};
    type.hInstance=instance;
    type.lpfnWndProc=Host;
    type.lpszClassName=editorClass;
    type.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    type.hbrBackground=GetSysColorBrush(COLOR_WINDOW);
    if (!RegisterClassW(&type) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
    // 不把输入线程的窗口挂到主线程的窗口树，避免同步焦点和窗口销毁相互等待。
    if (!CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST,editorClass,L"重命名",
        WS_POPUP|WS_BORDER|WS_CLIPCHILDREN,label.left,label.top,1,1,nullptr,nullptr,instance,this)) return;
    if (tracker) tracker->store(host);
    edit=CreateWindowExW(0,L"EDIT",text.c_str(),WS_CHILD|WS_VISIBLE|ES_CENTER|ES_AUTOHSCROLL|ES_NOHIDESEL,
        0,0,1,1,host,reinterpret_cast<HMENU>(1),instance,nullptr);
    hint=CreateWindowExW(0,L"STATIC",L"",WS_CHILD|SS_CENTER|SS_NOPREFIX|SS_EDITCONTROL,
        0,0,1,1,host,reinterpret_cast<HMENU>(2),instance,nullptr);
    if (!edit || !hint || !SetWindowSubclass(edit,Input,1,reinterpret_cast<DWORD_PTR>(this))) return;
    SetFont();
    if (problem) Notice(problem,true);
    else {
        Layout();
        ShowWindow(host,SW_SHOWNOACTIVATE);
        SetForegroundWindow(host);
        SetFocus(edit);
        SendMessageW(edit,EM_SETSEL,0,selection);
        SendMessageW(edit,EM_SCROLLCARET,0,0);
    }
    while (Alive()) {
        if (expires && GetTickCount64()>=expires) break;
        if (!expires && request!=Request::None) {
            const bool blur=request==Request::Blur;
            request=Request::None;
            if (blur && composing) break;
            const auto* error=Submit();
            if (!error || !Alive()) break;
            Notice(error,blur);
        }
        MSG msg{};
        if (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
            if (msg.message==WM_QUIT) {PostQuitMessage(static_cast<int>(msg.wParam));break;}
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        } else if (MsgWaitForMultipleObjectsEx(0,nullptr,100,QS_ALLINPUT,MWMO_INPUTAVAILABLE)==WAIT_FAILED) break;
    }
}

} // namespace

const wchar_t* RenameListedFile(const DesktopItem& item,const std::wstring& name,std::wstring& result) {
    result.clear();
    if (const auto error=Invalid(name)) return error;
    const auto slash=item.path.rfind(L'\\');
    if (slash==item.path.npos || slash+1>=item.path.size()) return L"原路径无效。";
    const auto original=Text(item.path).substr(slash+1);
    File file;
    if (const auto error=file.Open(item.path,true)) return Failure(error);
    const auto created=file.info.ftCreationTime;
    if (item.created!=((std::uint64_t(created.dwHighDateTime)<<32)|created.dwLowDateTime))
        return L"原项目已被替换，请重新读取桌面清单。";
    if (!(file.info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)) {
        const auto dot=original.rfind(L'.');
        if (dot!=original.npos && dot) {
            const auto ext=original.substr(dot);
            if ((Equal(ext,L".lnk") || Equal(ext,L".url") || Equal(ext,L".appref-ms")) &&
                (name.size()<=ext.size() || !Equal(Text(name).substr(name.size()-ext.size()),ext)))
                return L"请保留快捷方式原来的扩展名。";
        }
    }
    auto target=item.path.substr(0,slash+1)+name;
    if (item.path!=target) if (const auto error=file.Rename(target)) return Failure(error);
    result=std::move(target);
    return nullptr;
}

std::wstring RenameZoneFile(HWND owner,const std::wstring& path,RECT screenLabel,int dpi,
                            const std::atomic_bool& canceled,std::atomic<HWND>* dialog) {
    try {
        Editor editor(owner,path,screenLabel,dpi,canceled,dialog);
        editor.Run();
        return std::move(editor.result);
    } catch (...) {
        return {};
    }
}

std::wstring RenameZoneFile(HWND owner,const std::wstring& path,RECT screenLabel,int dpi) {
    const std::atomic_bool canceled{};
    return RenameZoneFile(owner,path,screenLabel,dpi,canceled);
}

} // namespace lume
