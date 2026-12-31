// Native smoke test. Run with a live Qingshi service, default Chinese mode,
// Shift switching and global_ascii=false. No system keyboard events are sent.
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <msctf.h>
#include <atlbase.h>
#include <atlcomcli.h>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <functional>
#include <string>

#define CHECK(call) do { HRESULT result = (call); if (FAILED(result)) { \
  printf("FAIL %d %s: %08lx\n", __LINE__, #call, result); exit(2); } } while(0)

static CComPtr<ITfCompartment> compartment(IUnknown* obj, REFGUID guid) {
  CComQIPtr<ITfCompartmentMgr> mgr(obj);
  CComPtr<ITfCompartment> value;
  CHECK(mgr->GetCompartment(guid, &value));
  return value;
}

static void set(ITfCompartment* comp, TfClientId id, LONG value) {
  CComVariant v(value);
  CHECK(comp->SetValue(id, &v));
  MSG msg;
  for (int i = 0; i < 100 && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++i)
    DispatchMessageW(&msg);
}

static LONG get(ITfCompartment* comp) {
  CComVariant v;
  CHECK(comp->GetValue(&v));
  return v.vt == VT_I4 ? v.lVal : -1;
}

// An unregistered DLL cannot subscribe to physical keys. Keep focus,
// document, compartment and event delivery on the real thread manager.
struct TestHost final : ITfThreadMgr, ITfKeystrokeMgr {
  ITfThreadMgr* real;
  explicit TestHost(ITfThreadMgr* mgr) : real(mgr) {}
  STDMETHODIMP QueryInterface(REFIID riid, void** out) override {
    if (riid == IID_ITfKeystrokeMgr)
      *out = static_cast<ITfKeystrokeMgr*>(this);
    else if (riid == IID_ITfThreadMgr || riid == IID_IUnknown)
      *out = static_cast<ITfThreadMgr*>(this);
    else
      return real->QueryInterface(riid, out);
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return 2; }
  STDMETHODIMP_(ULONG) Release() override { return 1; }
  STDMETHODIMP GetFocus(ITfDocumentMgr** doc) override { return real->GetFocus(doc); }
  STDMETHODIMP AdviseKeyEventSink(TfClientId, ITfKeyEventSink*, BOOL) override { return S_OK; }
  STDMETHODIMP UnadviseKeyEventSink(TfClientId) override { return S_OK; }
  STDMETHODIMP Activate(TfClientId*) override { return E_NOTIMPL; }
  STDMETHODIMP Deactivate() override { return E_NOTIMPL; }
  STDMETHODIMP CreateDocumentMgr(ITfDocumentMgr**) override { return E_NOTIMPL; }
  STDMETHODIMP EnumDocumentMgrs(IEnumTfDocumentMgrs**) override { return E_NOTIMPL; }
  STDMETHODIMP SetFocus(ITfDocumentMgr*) override { return E_NOTIMPL; }
  STDMETHODIMP AssociateFocus(HWND, ITfDocumentMgr*, ITfDocumentMgr**) override { return E_NOTIMPL; }
  STDMETHODIMP IsThreadFocus(BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP GetFunctionProvider(REFCLSID, ITfFunctionProvider**) override { return E_NOTIMPL; }
  STDMETHODIMP EnumFunctionProviders(IEnumTfFunctionProviders**) override { return E_NOTIMPL; }
  STDMETHODIMP GetGlobalCompartment(ITfCompartmentMgr**) override { return E_NOTIMPL; }
  STDMETHODIMP GetForeground(CLSID*) override { return E_NOTIMPL; }
  STDMETHODIMP TestKeyDown(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP TestKeyUp(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP KeyDown(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP KeyUp(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP GetPreservedKey(ITfContext*, const TF_PRESERVEDKEY*, GUID*) override { return E_NOTIMPL; }
  STDMETHODIMP IsPreservedKey(REFGUID, const TF_PRESERVEDKEY*, BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP PreserveKey(TfClientId, REFGUID, const TF_PRESERVEDKEY*, const WCHAR*, ULONG) override { return E_NOTIMPL; }
  STDMETHODIMP UnpreserveKey(REFGUID, const TF_PRESERVEDKEY*) override { return E_NOTIMPL; }
  STDMETHODIMP SetPreservedKeyDescription(REFGUID, const WCHAR*, ULONG) override { return E_NOTIMPL; }
  STDMETHODIMP GetPreservedKeyDescription(REFGUID, BSTR*) override { return E_NOTIMPL; }
  STDMETHODIMP SimulatePreservedKey(ITfContext*, REFGUID, BOOL*) override { return E_NOTIMPL; }
};

struct Readback final : ITfEditSession {
  ITfContext* ctx;
  int count = -1;
  wchar_t last = 0;
  std::wstring text;
  std::function<void()> whileReading;
  bool moveToStart = false;
  bool replacePreedit = false;
  explicit Readback(ITfContext* context) : ctx(context) {}
  STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
    *out = nullptr;
    if (iid != IID_IUnknown && iid != IID_ITfEditSession)
      return E_NOINTERFACE;
    *out = static_cast<ITfEditSession*>(this);
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return 2; }
  STDMETHODIMP_(ULONG) Release() override { return 1; }
  STDMETHODIMP DoEditSession(TfEditCookie ec) override {
    if (whileReading) {
      whileReading();
      return S_OK;
    }
    CComPtr<ITfRange> start, end;
    CHECK(ctx->GetStart(ec, &start));
    if (replacePreedit) {
      LONG shifted = 0;
      CHECK(start->ShiftEnd(ec, 1, &shifted, nullptr));
      if (shifted != 1)
        return E_FAIL;
      return start->SetText(ec, 0, L"改", 1);
    }
    if (moveToStart) {
      TF_SELECTION selection{start, {TF_AE_NONE, FALSE}};
      return ctx->SetSelection(ec, 1, &selection);
    }
    CHECK(ctx->GetEnd(ec, &end));
    CHECK(start->ShiftEndToRange(ec, end, TF_ANCHOR_END));
    wchar_t buffer[256]{};
    ULONG length = 0;
    CHECK(start->GetText(ec, 0, buffer, ARRAYSIZE(buffer), &length));
    text.assign(buffer, length);
    if (length) last = buffer[length - 1];
    for (ULONG i = 0; i < length; ++i)
      if (buffer[i] < 0x4e00 || buffer[i] > 0x9fff)
        return S_FALSE;
    count = static_cast<int>(length);
    return S_OK;
  }
};

int wmain(int argc, wchar_t** argv) {
  if (argc != 2) return 2;
  setvbuf(stdout, nullptr, _IONBF, 0);
  CHECK(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
  HMODULE dll = LoadLibraryW(argv[1]);
  if (!dll) { printf("LoadLibrary failed %lu\n", GetLastError()); return 2; }
  auto factoryFor = (decltype(&DllGetClassObject))GetProcAddress(dll, "DllGetClassObject");
  if (!factoryFor) return 2;
  CLSID clsid;
  CHECK(CLSIDFromString(L"{A3F4CDED-B1E9-41EE-9CA6-7B4D0DE6CB0A}", &clsid));
  CComPtr<IClassFactory> factory;
  CHECK(factoryFor(clsid, IID_PPV_ARGS(&factory)));
  CComPtr<ITfTextInputProcessorEx> tip;
  CHECK(factory->CreateInstance(nullptr, IID_PPV_ARGS(&tip)));
  CComPtr<ITfThreadMgrEx> mgr;
  CHECK(mgr.CoCreateInstance(CLSID_TF_ThreadMgr));
  TfClientId host, id;
  CHECK(mgr->ActivateEx(&host, TF_TMAE_NOACTIVATETIP));
  CComQIPtr<ITfClientId> clients(mgr);
  CHECK(clients->GetClientId(clsid, &id));
  CComPtr<ITfDocumentMgr> doc;
  CHECK(mgr->CreateDocumentMgr(&doc));
  TfEditCookie cookie;
  CComPtr<ITfContext> ctx, other;
  CHECK(doc->CreateContext(host, 0, nullptr, &ctx, &cookie));
  CHECK(doc->Push(ctx));
  CHECK(mgr->SetFocus(doc));
  TestHost bridge(mgr);
  CHECK(tip->ActivateEx(&bridge, id, 0));
  CComQIPtr<ITfKeyEventSink> keys(tip);
  CComQIPtr<ITfThreadFocusSink> focus(tip);
  auto open = compartment(mgr, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
  auto flags = compartment(mgr, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION);
  auto disabled = compartment(ctx, GUID_COMPARTMENT_KEYBOARD_DISABLED);
  int failures = 0;
  auto expect = [&](const char* name, bool ok) {
    printf("%s %s (open=%ld flags=%ld)\n", ok ? "PASS" : "FAIL", name,
           get(open), get(flags));
    failures += !ok;
  };
  auto key = [&](UINT vk, ITfContext* target, bool test=false, bool up=false) {
    BOOL eaten = FALSE;
    LPARAM data = 1 | (MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16);
    if (up) data |= 0xc0000000;
    if (test) { CHECK(keys->OnTestKeyDown(target, vk, data, &eaten)); }
    else if (up) { CHECK(keys->OnKeyUp(target, vk, data, &eaten)); }
    else { CHECK(keys->OnKeyDown(target, vk, data, &eaten)); }
    return eaten != FALSE;
  };
  CHECK(focus->OnSetThreadFocus());
  auto textLength = [&]() {
    Readback read(ctx);
    HRESULT hr = E_FAIL;
    CHECK(ctx->RequestEditSession(id, &read, TF_ES_SYNC | TF_ES_READ, &hr));
    CHECK(hr);
    return read.count;
  };
  expect("fast first character", key('G', ctx) && key(VK_SPACE, ctx) && textLength() == 1);
  CComQIPtr<ITfContextOwnerCompositionServices> owner(ctx);
  if (!owner) return 2;
  bool started = key('G', ctx);
  CHECK(owner->TerminateComposition(nullptr));
  expect("host ended preedit before selection",
         started && key(VK_SPACE, ctx) && textLength() == 2);
  bool complete = true;
  for (int i = 0; i < 20; ++i) {
    if (!key('G', ctx, true) || !key('G', ctx, true) || !key('G', ctx) ||
        !key(VK_SPACE, ctx, true) || !key(VK_SPACE, ctx) ||
        textLength() != 3 + i) {
      complete = false;
      break;
    }
  }
  expect("20 rapid commits with repeated Word tests", complete);
  started = key('G', ctx);
  CHECK(owner->TerminateComposition(nullptr));
  key(VK_ESCAPE, ctx);
  expect("cancel after external termination", started && textLength() == 22);
  // Default Wubi86. Check the real committed character, not just whether
  // the key was eaten. Synthetic hosts may rebuild lParam between callbacks.
  auto commitMatches = [&](wchar_t expected) {
    bool selected = key(VK_SPACE, ctx);
    Readback read(ctx);
    HRESULT hr = E_FAIL;
    CHECK(ctx->RequestEditSession(id, &read, TF_ES_SYNC | TF_ES_READ, &hr));
    CHECK(hr);
    if (selected && read.last != expected) {
      if ((expected == L'中' && read.last == L'吕') ||
          (expected == L'国' && read.last == L'男'))
        printf("single letter produced the doubled-code candidate\n");
    }
    return selected && read.last == expected;
  };
  BOOL eaten = FALSE;
  for (UINT vk : {'K', 'L'}) {
    const wchar_t single = vk == 'K' ? L'中' : L'国';
    const wchar_t twice = vk == 'K' ? L'吕' : L'男';
    key(vk, ctx, true);
    CHECK(keys->OnKeyDown(ctx, vk, 1, &eaten));
    expect(vk == 'K' ? "K / rebuilt lParam" : "L / rebuilt lParam",
           commitMatches(single));
    CHECK(keys->OnTestKeyDown(ctx, vk, 0, &eaten));
    key(vk, ctx, true);
    key(vk, ctx);
    expect(vk == 'K' ? "K / repeated test" : "L / repeated test",
           commitMatches(single));
    key(vk, ctx);
    CHECK(keys->OnKeyUp(ctx, vk, 1, &eaten));
    expect(vk == 'K' ? "K / missing release flag" : "L / missing release flag",
           commitMatches(single));
    for (int i = 0; i < 2; ++i) {
      key(vk, ctx, true);
      key(vk, ctx);
      key(vk, ctx, false, true);
    }
    expect(vk == 'K' ? "intentional KK" : "intentional LL", commitMatches(twice));
    key(vk, ctx);
    key(vk, ctx);
    expect(vk == 'K' ? "direct KK" : "direct LL", commitMatches(twice));
  }
  expect("initial Chinese letter", key('G', ctx));
  key(VK_ESCAPE, ctx);
  set(open, host, 0);
  expect("Chinese after host closes keyboard", get(open) && key('G', ctx));
  key(VK_ESCAPE, ctx);
  set(flags, host, TF_CONVERSIONMODE_ROMAN);
  expect("restore native mode and retain other flags",
         get(flags) == (TF_CONVERSIONMODE_NATIVE | TF_CONVERSIONMODE_ROMAN));
  for (int i=0; i<20; ++i)
    set(open, host, 0);
  expect("repeated close notifications", get(open) && key('G', ctx));
  key(VK_ESCAPE, ctx);
  CHECK(keys->OnSetFocus(FALSE));
  set(open, host, 0);
  expect("inactive keyboard stays closed", !get(open) && !key('G',ctx));
  CHECK(keys->OnSetFocus(TRUE));
  expect("keyboard reactivated", get(open) && key('G',ctx));
  key(VK_ESCAPE, ctx);
  CHECK(focus->OnKillThreadFocus());
  CHECK(mgr->SetFocus(nullptr));
  CHECK(mgr->SetFocus(doc));
  CHECK(focus->OnSetThreadFocus());
  expect("Chinese after focus return", key('G', ctx));
  key(VK_ESCAPE, ctx);
  set(disabled, host, 1);
  expect("disabled editor bypass", !key('G', ctx));
  set(disabled, host, 0);
  expect("duplicate Word tests", key('G',ctx,true) && key('G',ctx,true) && key('G',ctx));
  key(VK_ESCAPE,ctx);
  key('G',ctx,true);
  expect("different key after incomplete test", !key(VK_F12,ctx));
  key(VK_ESCAPE,ctx);
  CHECK(doc->CreateContext(host, 0, nullptr, &other, &cookie));
  CHECK(doc->Push(other));
  expect("stale document bypass", !key('G',ctx));
  expect("nested editor", key('G',other));
  key(VK_ESCAPE,other);
  CHECK(doc->Pop(0));
  expect("return from nested editor", key('G',ctx));
  key(VK_ESCAPE,ctx);
  key(VK_SHIFT,ctx);
  key(VK_SHIFT,ctx,false,true);
  expect("intentional English", !key('G',ctx));
  set(open, host, 0);
  CHECK(focus->OnKillThreadFocus());
  CHECK(focus->OnSetThreadFocus());
  expect("preserve English on restore", !key('G',ctx));
  key(VK_SHIFT,ctx);
  key(VK_SHIFT,ctx,false,true);
  expect("Shift back to Chinese", key('G',ctx));
  key(VK_ESCAPE,ctx);
  auto contents = [&](ITfContext* target) {
    Readback read(target);
    HRESULT hr = E_FAIL;
    CHECK(target->RequestEditSession(id, &read, TF_ES_SYNC | TF_ES_READ, &hr));
    CHECK(hr);
    return read.text;
  };
  auto flush = [&]() {
    MSG message;
    for (int i = 0; i < 12; ++i) {
      while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
        DispatchMessageW(&message);
      Sleep(2);
    }
  };
  auto duringRead = [&](std::function<void()> send, ITfContext* target = nullptr) {
    if (!target) target = ctx;
    Readback lock(target);
    lock.whileReading = send;
    HRESULT hr = E_FAIL;
    CHECK(target->RequestEditSession(id, &lock, TF_ES_SYNC | TF_ES_READ, &hr));
    CHECK(hr);
    flush();
  };
  auto type = [&](ITfContext* target, UINT vk) {
    key(vk, target, true);
    key(vk, target);
    key(vk, target, false, true);
    key(VK_SPACE, target, true);
    key(VK_SPACE, target);
    key(VK_SPACE, target, false, true);
  };
  auto before = contents(ctx);
  key('K', ctx, true);
  key('K', ctx);
  LPARAM repeat = 0x40000001 | (MapVirtualKeyW('K', MAPVK_VK_TO_VSC) << 16);
  CHECK(keys->OnTestKeyDown(ctx, 'K', repeat, &eaten));
  CHECK(keys->OnKeyDown(ctx, 'K', repeat, &eaten));
  key('K', ctx, false, true);
  key(VK_SPACE, ctx);
  expect("held key repeat", contents(ctx) == before + L"吕");

  before = contents(ctx);
  duringRead([&]() { type(ctx, 'K'); type(ctx, 'L'); });
  expect("two commits while host holds read lock", contents(ctx) == before + L"中国");
  key(VK_ESCAPE, ctx);
  before = contents(ctx);
  duringRead([&]() { key('K', ctx); key(VK_ESCAPE, ctx); });
  expect("cancel while editor busy", contents(ctx) == before);

  CComPtr<ITfDocumentMgr> searchDoc;
  CComPtr<ITfContext> search;
  CHECK(mgr->CreateDocumentMgr(&searchDoc));
  CHECK(searchDoc->CreateContext(host, 0, nullptr, &search, &cookie));
  CHECK(searchDoc->Push(search));
  before = contents(ctx);
  key('K', ctx, true);
  CHECK(mgr->SetFocus(searchDoc));
  type(search, 'L');
  flush();
  expect("no preedit carried into search", contents(search) == L"国");
  CHECK(mgr->SetFocus(doc));
  flush();
  expect("no stray preedit in first editor", contents(ctx) == before);
  type(ctx, 'K');
  expect("first letter after returning", contents(ctx) == before + L"中");
  before = contents(ctx);
  // With TF_TMAE_NOACTIVATETIP the test thread may coalesce two changes
  // within a single lock. Deliver the two notifications explicitly.
  CComQIPtr<ITfThreadMgrEventSink> documents(tip);
  duringRead([&]() {
    key('K', ctx);
    CHECK(mgr->SetFocus(searchDoc));
    CHECK(documents->OnSetFocus(searchDoc, doc));
    CHECK(mgr->SetFocus(doc));
    CHECK(documents->OnSetFocus(doc, searchDoc));
  });
  type(ctx, 'L');
  expect("focus notifications before delayed write", contents(ctx) == before + L"国");

  before = contents(ctx);
  auto searchBefore = contents(search);
  duringRead([&]() {
    key('K', ctx);
    CHECK(mgr->SetFocus(searchDoc));
    type(search, 'L');
    CHECK(mgr->SetFocus(doc));
  });
  expect("delayed callback cannot cross documents", contents(ctx) == before &&
         contents(search) == searchBefore + L"国");
  duringRead([&]() {
    type(ctx, 'K');
    key('L', ctx);
  });
  key(VK_SPACE, ctx);
  expect("confirmed text then pending code", contents(ctx) == before + L"中国");

  before = contents(ctx);
  key('K', ctx);
  set(disabled, host, 1);
  expect("disable in mid-composition", !key('L', ctx));
  set(disabled, host, 0);
  type(ctx, 'L');
  flush();
  expect("no unfinished code after re-enable", contents(ctx) == before + L"国");
  key(VK_ESCAPE, ctx);
  before = contents(ctx);
  duringRead([&]() {
    key('K', ctx);
    set(disabled, host, 1);
  });
  set(disabled, host, 0);
  type(ctx, 'L');
  expect("disable while waiting for edit", contents(ctx) == before + L"国");
  key(VK_ESCAPE, ctx);

  before = contents(ctx);
  key('K', ctx);
  Readback move(ctx);
  move.moveToStart = true;
  HRESULT moved = E_FAIL;
  CHECK(ctx->RequestEditSession(host, &move, TF_ES_SYNC | TF_ES_READWRITE, &moved));
  CHECK(moved);
  flush();
  type(ctx, 'L');
  expect("caret moved outside preedit", contents(ctx) == L"国" + before);
  key(VK_ESCAPE, ctx);
  CHECK(ctx->RequestEditSession(host, &move, TF_ES_SYNC | TF_ES_READWRITE, &moved));
  CHECK(moved);
  before = contents(ctx);
  key('K', ctx);
  if (contents(ctx) == L"k" + before) {
    Readback replace(ctx);
    replace.replacePreedit = true;
    CHECK(ctx->RequestEditSession(host, &replace, TF_ES_SYNC | TF_ES_READWRITE, &moved));
    CHECK(moved);
    key(VK_ESCAPE, ctx);
    flush();
    expect("cancel preserves host replacement", contents(ctx) == L"改" + before);
  } else {
    key(VK_ESCAPE, ctx);
    printf("SKIP replacement test: no inline code\n");
  }
  CHECK(mgr->SetFocus(searchDoc));
  // Only change the test thread's keyboard state. No synthetic input is
  // sent to any real application or to the user's active editor.
  BYTE original[256]{};
  if (!GetKeyboardState(original)) return 2;
  auto modifiers = [](bool shift, bool ctrl) {
    BYTE state[256]{};
    if (shift) state[VK_SHIFT] = state[VK_LSHIFT] = 0x80;
    if (ctrl) state[VK_CONTROL] = state[VK_LCONTROL] = 0x80;
    if (!SetKeyboardState(state)) exit(2);
  };
  modifiers(false, false);
  auto dispatch = [&](UINT vk, bool retest = false, bool rebuild = true) {
    LPARAM data = 1 | (MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16);
    BOOL handled = FALSE;
    CHECK(keys->OnTestKeyDown(search, vk, data, &handled));
    if (!handled) return false;
    if (retest)
      CHECK(keys->OnTestKeyDown(search, vk, 0, &handled));
    CHECK(keys->OnKeyDown(search, vk, rebuild ? 1 : data, &handled));
    BOOL released = FALSE;
    CHECK(keys->OnTestKeyUp(search, vk, data | 0xc0000000, &released));
    if (released)
      CHECK(keys->OnKeyUp(search, vk, 1, &released));
    return handled != FALSE;
  };
  auto checkKey = [&](const char* name, UINT vk, const wchar_t* expected,
                      bool retest = false, bool rebuild = true) {
    auto old = contents(search);
    bool handled = dispatch(vk, retest, rebuild);
    auto text = contents(search);
    if (text != old + expected)
      printf("delta=%d expected=%zu\n", int(text.size()) - int(old.size()),
             wcslen(expected));
    expect(name, handled && text == old + expected);
  };
  checkKey("comma / ordinary", VK_OEM_COMMA, L"，", false, false);
  checkKey("comma / rebuilt flags", VK_OEM_COMMA, L"，");
  checkKey("comma / repeated test", VK_OEM_COMMA, L"，", true);
  checkKey("period / rebuilt flags", VK_OEM_PERIOD, L"。");
  checkKey("semicolon / rebuilt flags", VK_OEM_1, L"；");
  checkKey("backslash / rebuilt flags", VK_OEM_5, L"、");
  checkKey("left bracket", VK_OEM_4, L"「");
  checkKey("right bracket", VK_OEM_6, L"」");
  modifiers(true, false);
  checkKey("shift comma", VK_OEM_COMMA, L"《");
  checkKey("shift period", VK_OEM_PERIOD, L"》");
  checkKey("question mark", VK_OEM_2, L"？");
  checkKey("exclamation", '1', L"！");
  checkKey("colon", VK_OEM_1, L"：");
  checkKey("two-character ellipsis", '6', L"……");
  checkKey("two-character dash", VK_OEM_MINUS, L"——");
  modifiers(false, false);
  before = contents(search);
  dispatch(VK_OEM_COMMA);
  dispatch(VK_OEM_COMMA);
  expect("two deliberate commas", contents(search) == before + L"，，");
  before = contents(search);
  key(VK_OEM_COMMA, search);
  key(VK_OEM_COMMA, search);
  key(VK_OEM_COMMA, search, false, true);
  expect("two direct commas", contents(search) == before + L"，，");
  before = contents(search);
  key(VK_OEM_COMMA, search, true);
  key(VK_OEM_COMMA, search);
  repeat = 0x40000001 | (MapVirtualKeyW(VK_OEM_COMMA, MAPVK_VK_TO_VSC) << 16);
  for (int i = 0; i < 4; ++i) {
    CHECK(keys->OnTestKeyDown(search, VK_OEM_COMMA, repeat, &eaten));
    CHECK(keys->OnKeyDown(search, VK_OEM_COMMA, 1, &eaten));
  }
  key(VK_OEM_COMMA, search, false, true);
  expect("held comma repeats", contents(search) == before + L"，，，，，");
  before = contents(search);
  duringRead([&]() {
    dispatch(VK_OEM_COMMA, true);
    dispatch(VK_OEM_PERIOD, true);
    dispatch('K', true);
    dispatch(VK_SPACE, true);
    dispatch(VK_OEM_COMMA, true);
  }, search);
  expect("delayed punctuation with selection", contents(search) == before + L"，。中，");
  before = contents(search);
  modifiers(true, false);
  dispatch(VK_OEM_7, true);
  dispatch(VK_OEM_7, true);
  modifiers(false, false);
  expect("paired quotes", contents(search) == before + L"“”");
  before = contents(search);
  dispatch('K');
  dispatch(VK_OEM_PERIOD, true);
  dispatch(VK_OEM_COMMA, true);
  dispatch(VK_SPACE);
  expect("page forward and back", contents(search) == before + L"中");
  for (UINT choice : {VK_OEM_1, VK_OEM_7}) {
    before = contents(search);
    key('K', search);
    key(choice, search);
    auto reference = contents(search);
    auto selected = reference.substr(before.size());
    key('K', search);
    bool once = dispatch(choice, true);
    expect(choice == VK_OEM_1 ? "semicolon selection" : "apostrophe selection",
           once && selected.size() == 1 && contents(search) == reference + selected);
    key(VK_ESCAPE, search);
  }
  before = contents(search);
  key('K', search);
  bool handled = dispatch(VK_SPACE);
  expect("space selects once", handled && contents(search) == before + L"中");
  before = contents(search);
  key('L', search);
  handled = dispatch('1');
  expect("number selects once", handled && contents(search) == before + L"国");
  before = contents(search);
  key('K', search);
  key('K', search);
  handled = dispatch(VK_BACK);
  key(VK_SPACE, search);
  expect("one backspace removes one letter", handled && contents(search) == before + L"中");
  before = contents(search);
  key('K', search);
  handled = dispatch(VK_OEM_COMMA);
  expect("letter and comma", handled && contents(search) == before + L"中，");
  before = contents(search);
  modifiers(false, true);
  expect("Ctrl+C passthrough", !dispatch('C') && contents(search) == before);
  modifiers(false, false);
  key(VK_SHIFT, search);
  key(VK_SHIFT, search, false, true);
  expect("English punctuation passthrough", !dispatch(VK_OEM_COMMA) &&
         contents(search) == before);
  key(VK_SHIFT, search);
  key(VK_SHIFT, search, false, true);
  if (!SetKeyboardState(original)) return 2;
  CHECK(mgr->SetFocus(doc));
  CHECK(searchDoc->Pop(TF_POPF_ALL));
  CHECK(tip->Deactivate());
  set(open, host, 0);
  expect("deactivated service leaves keyboard closed", !get(open));
  CHECK(mgr->SetFocus(nullptr));
  CHECK(doc->Pop(TF_POPF_ALL));
  CHECK(mgr->Deactivate());
  return failures ? 1 : 0;
}
