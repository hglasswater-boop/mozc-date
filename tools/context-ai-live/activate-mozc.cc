#include <windows.h>
#include <msctf.h>
#include <cstdio>

int wmain() {
  const CLSID clsid = {0x10a67bc8,0x22fa,0x4a59,{0x90,0xdc,0x25,0x46,0x65,0x2c,0x56,0xbf}};
  const GUID profile = {0x186f700c,0x71cf,0x43fe,{0xa0,0x0e,0xaa,0xcb,0x1d,0x9e,0x6d,0x3d}};
  const LANGID lang = MAKELANGID(LANG_JAPANESE, SUBLANG_DEFAULT);
  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
  ITfInputProcessorProfiles* prefs = nullptr;
  HRESULT hr = CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
      CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&prefs));
  if (FAILED(hr)) { std::printf("create=%08lx\n", hr); return 2; }
  const HRESULT enable = prefs->EnableLanguageProfile(clsid, lang, profile, TRUE);
  const HRESULT change = prefs->ChangeCurrentLanguage(lang);
  ITfInputProcessorProfileMgr* mgr = nullptr;
  hr = prefs->QueryInterface(IID_PPV_ARGS(&mgr));
  if (FAILED(hr)) return 3;
  const HRESULT activate = mgr->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR,
      lang, clsid, profile, nullptr, TF_IPPMF_FORSESSION | TF_IPPMF_ENABLEPROFILE |
      TF_IPPMF_DONTCARECURRENTINPUTLANGUAGE);
  TF_INPUTPROCESSORPROFILE active = {};
  const HRESULT get = mgr->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &active);
  const bool matched = get == S_OK && active.clsid == clsid &&
      active.guidProfile == profile;
  std::printf("enable=%08lx change=%08lx activate=%08lx active=%08lx matched=%d\n",
      enable, change, activate, get, matched);
  mgr->Release();
  prefs->Release();
  CoUninitialize();
  return (activate == S_OK && matched) ? 0 : 4;
}
