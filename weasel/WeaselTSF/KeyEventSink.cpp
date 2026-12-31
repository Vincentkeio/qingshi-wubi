#include "stdafx.h"
#include "WeaselIPC.h"
#include "WeaselTSF.h"
#include <KeyEvent.h>
#include "CandidateList.h"
#include "QingshiDiag.h"

void WeaselTSF::_ResetKeyState() {
  _testedContext.Release();
  _prevKeyEvent = weasel::KeyEvent();
  _prevEaten = FALSE;
  _keyCountToSimulate = 0;
}

// 按键为什么被放行给应用 —— 每秒最多记一条，用来定位"某些程序里打不了字"。
static void DiagKeyPassthrough(const wchar_t* reason) {
  static thread_local ULONGLONG next_allowed = 0;
  const ULONGLONG now = ::GetTickCount64();
  if (now < next_allowed)
    return;
  next_allowed = now + 1000;
  qingshi::diag::Log(L"key passthrough: %s", reason);
}

// 青石：Shift + 字母 直接输出（不进编码）。开关存在注册表，默认开启。
static bool QingshiShiftLetterDirect() {
  DWORD value = 1;
  DWORD size = sizeof(value);
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Rime\\Weasel", 0,
                    KEY_READ, &key) == ERROR_SUCCESS) {
    RegQueryValueExW(key, L"QingshiShiftLetterDirect", nullptr, nullptr,
                     reinterpret_cast<LPBYTE>(&value), &size);
    RegCloseKey(key);
  }
  return value != 0;
}

void WeaselTSF::_ProcessKeyEvent(WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
  // Shift + 字母：不交给输入法，让应用自己输出大写字母
  // 用 GetAsyncKeyState 读实时键态，GetKeyState 在 TSF 回调里可能滞后，
  // 会把 Shift 已松开的情况误判成按住，导致字母一直不进输入法。
  if (!_status.composing && wParam >= 'A' && wParam <= 'Z' &&
      (::GetAsyncKeyState(VK_SHIFT) & 0x8000) &&
      !(::GetAsyncKeyState(VK_CONTROL) & 0x8000) &&
      !(::GetAsyncKeyState(VK_MENU) & 0x8000) && QingshiShiftLetterDirect()) {
    // Rime already saw Shift-down. Let it observe a non-modifier release so
    // AsciiComposer knows this was a chord, not a standalone Shift tap. A
    // release event never inserts a character; the application still receives
    // the real letter normally, and the eventual Shift-up won't change modes.
    m_client.ProcessKeyEvent(weasel::KeyEvent(
        static_cast<UINT>(wParam), ibus::SHIFT_MASK | ibus::RELEASE_MASK));
    *pfEaten = FALSE;
    return;
  }
  weasel::KeyEvent ke;
  if (!GetKeyboardState(_lpbKeyState)) {
    *pfEaten = FALSE;
    return;
  }
  if (!ConvertKeyEvent(static_cast<UINT>(wParam), lParam, _lpbKeyState, ke)) {
    /* Unknown key event */
    *pfEaten = FALSE;
  } else {
    // ── 候选调序快捷键 ────────────────────────────────────────────
    // Ctrl+数字   = 把该候选置顶到本编码第一位
    // Ctrl+Shift+数字 = 撤掉本编码的全部置顶
    // 规则写到 shadow_<方案>.yaml，服务端立刻重排并刷新，不部署、不重启。
    if (_status.composing && !(ke.mask & ibus::RELEASE_MASK) &&
        (ke.mask & ibus::CONTROL_MASK) && ke.keycode >= '1' &&
        ke.keycode <= '9' && !(ke.mask & (1 << 3)) &&
        !((ke.mask & ibus::SHIFT_MASK) && ke.keycode == '5')) {
      const int action = (ke.mask & ibus::SHIFT_MASK) ? WEASEL_SHADOW_UNPIN
                                                      : WEASEL_SHADOW_PIN;
      const size_t idx = static_cast<size_t>(ke.keycode - '1');
      if (m_client.AdjustShadow(action, idx)) {
        *pfEaten = TRUE;
        return;
      }
    }

    // cheet key code when vertical auto reverse happened, swap up and down
    if (_cand->GetIsReposition()) {
      if (ke.keycode == ibus::Up)
        ke.keycode = ibus::Down;
      else if (ke.keycode == ibus::Down)
        ke.keycode = ibus::Up;
    }
    // 候选窗被本地重排过：空格 / 数字键按「界面上的顺序」选词。
    // 不换算的话显示是第一位的「仰泳」，按空格上屏的却是引擎里的第一个「你」。
    if (_cand && _cand->has_display_order() && _status.composing &&
        !(ke.mask & ibus::RELEASE_MASK) &&
        !(ke.mask & (ibus::SHIFT_MASK | ibus::CONTROL_MASK | (1 << 3)))) {
      size_t display_index = static_cast<size_t>(-1);
      if (ke.keycode == 0x20) {
        display_index = 0;   // 空格 = 上屏界面上第一个
      } else if (ke.keycode >= '1' && ke.keycode <= '9') {
        const size_t d = static_cast<size_t>(ke.keycode - '1');
        if (d < _cand->display_order_size())
          display_index = d;
      } else if (ke.keycode == 0x3B /* ; */ || ke.keycode == 0x27 /* ' */) {
        // 方案里 alternative_select_keys: "1;'" —— 分号选第 2 位、单引号选第 3 位。
        // 这两个键不走 process_key 的数字选词路径，必须在这里换算，否则
        // 显示重排了、按 ; 拿到的还是引擎里的第 2 个。
        const size_t d = (ke.keycode == 0x3B) ? 1 : 2;
        if (d < _cand->display_order_size())
          display_index = d;
      }
      if (display_index != static_cast<size_t>(-1)) {
        const size_t orig = _cand->display_to_original(display_index);
        m_client.SelectCandidateOnCurrentPage(orig);
        // Selection only changes the server state. Collect the commit now,
        // even if the host never sends a key-up after a selection.
        m_client.ProcessKeyEvent(weasel::KeyEvent(ibus::Select, 0));
        *pfEaten = TRUE;
        return;
      }
    }

    // A host may discard the injected Caps Lock pair. An outstanding
    // simulation must never cause ordinary keys to bypass the engine.
    if (ke.keycode != ibus::Caps_Lock)
      _keyCountToSimulate = 0;
    if (!_keyCountToSimulate)
      *pfEaten = (BOOL)m_client.ProcessKeyEvent(ke);
    if (!*pfEaten && !_keyCountToSimulate)
      DiagKeyPassthrough(_status.ascii_mode ? L"ascii-mode" : L"rime-declined");

    if (ke.keycode == ibus::Caps_Lock) {
      if (_prevKeyEvent.keycode == ibus::Caps_Lock && _prevEaten == TRUE &&
          (ke.mask & ibus::RELEASE_MASK) && (!_keyCountToSimulate)) {
        if ((GetKeyState(VK_CAPITAL) & 0x01)) {
          if (_committed || (!*pfEaten && _status.composing)) {
            _keyCountToSimulate = 2;
            INPUT inputs[2];
            inputs[0].type = INPUT_KEYBOARD;
            inputs[0].ki = {VK_CAPITAL, 0, 0, 0, 0};
            inputs[1].type = INPUT_KEYBOARD;
            inputs[1].ki = {VK_CAPITAL, 0, KEYEVENTF_KEYUP, 0, 0};
            ::SendInput(sizeof(inputs) / sizeof(INPUT), inputs, sizeof(INPUT));
          }
        }
        *pfEaten = TRUE;
      }
      if (_keyCountToSimulate)
        _keyCountToSimulate--;
    }

    _prevEaten = *pfEaten;
    _prevKeyEvent = ke;
  }
}

STDMETHODIMP WeaselTSF::OnSetFocus(BOOL fForeground) {
  _keyboardForeground = !!fForeground;
  if (fForeground) {
    _RestoreKeyboardOpen();
    m_client.FocusIn();
  } else {
    _ResetKeyState();
    m_client.FocusOut();
    _AbortComposition();
  }

  return S_OK;
}

// Ignore repeat count, transition flags and reconstructed scan codes when
// matching a TSF test with its delivery. Only a handful of virtual keys
// actually encode different actions in the scan or extended-key bits.
static bool SameKeyVariant(WPARAM key, KeyInfo tested, KeyInfo delivered) {
  switch (key) {
    case VK_SHIFT:
      return !tested.scanCode || !delivered.scanCode ||
             tested.scanCode == delivered.scanCode;
    case VK_CONTROL:
    case VK_MENU:
    case VK_RETURN:
      return !tested.scanCode || !delivered.scanCode ||
             tested.isExtended == delivered.isExtended;
    case VK_PACKET:
      return tested.scanCode == delivered.scanCode;
    default:
      return true;
  }
}

// Word may test the same key repeatedly. Some editors skip the test or
// the final notification. Never reuse a result for a different key or field.
HRESULT WeaselTSF::_DispatchKey(ITfContext* context, WPARAM key, LPARAM data,
                                BOOL* eaten, bool test, bool up) {
  if (!eaten)
    return E_INVALIDARG;
  *eaten = FALSE;
  if (!context || !_pThreadMgr || !_keyboardForeground || _IsKeyboardDisabled(context) ||
      (_isToOpenClose && !_IsKeyboardOpen())) {
    _ResetKeyState();
    DiagKeyPassthrough(L"inactive-context-or-closed");
    return S_OK;
  }
  _LeavePreviousContext(context);
  if (_testedContext && _testedKey == key && _testedUp == up &&
      SameKeyVariant(key, _testedData, data) &&
      (_testedContext == context || _testedContext.IsEqualObject(context))) {
    // Consume just the tested event. A second delivery with no test is a
    // new key, even within the same millisecond or during auto-repeat.
    if (!test)
      _testedContext.Release();
    *eaten = TRUE;
    return S_OK;
  }
  _testedContext.Release();
  if (!_EnsureServerConnected()) {
    DiagKeyPassthrough(L"no-server");
    return S_OK;
  }

  // The TSF callback identifies the direction. A synthesized KeyUp may
  // still carry the key-down flags, which would type the letter twice.
  KeyInfo info(data);
  info.isKeyUp = up;
  _ProcessKeyEvent(key, static_cast<UINT32>(info), eaten);
  if (test && *eaten) {
    _testedContext = context;
    _testedKey = key;
    _testedData = data;
    _testedUp = up;
  }
  _UpdateComposition(context);
  return S_OK;
}

STDMETHODIMP WeaselTSF::OnTestKeyDown(ITfContext* context, WPARAM key,
                                       LPARAM data, BOOL* eaten) {
  return _DispatchKey(context, key, data, eaten, true, false);
}

STDMETHODIMP WeaselTSF::OnKeyDown(ITfContext* context, WPARAM key,
                                       LPARAM data, BOOL* eaten) {
  return _DispatchKey(context, key, data, eaten, false, false);
}

STDMETHODIMP WeaselTSF::OnTestKeyUp(ITfContext* context, WPARAM key,
                                       LPARAM data, BOOL* eaten) {
  return _DispatchKey(context, key, data, eaten, true, true);
}

STDMETHODIMP WeaselTSF::OnKeyUp(ITfContext* context, WPARAM key,
                                       LPARAM data, BOOL* eaten) {
  return _DispatchKey(context, key, data, eaten, false, true);
}

STDMETHODIMP WeaselTSF::OnPreservedKey(ITfContext* pContext,
                                       REFGUID rguid,
                                       BOOL* pfEaten) {
  *pfEaten = FALSE;
  return S_OK;
}

BOOL WeaselTSF::_InitKeyEventSink() {
  com_ptr<ITfKeystrokeMgr> pKeystrokeMgr;
  HRESULT hr;

  if (_pThreadMgr->QueryInterface(&pKeystrokeMgr) != S_OK)
    return FALSE;

  hr = pKeystrokeMgr->AdviseKeyEventSink(_tfClientId, (ITfKeyEventSink*)this,
                                         TRUE);

  return (hr == S_OK);
}

void WeaselTSF::_UninitKeyEventSink() {
  com_ptr<ITfKeystrokeMgr> pKeystrokeMgr;

  if (_pThreadMgr->QueryInterface(&pKeystrokeMgr) != S_OK)
    return;

  pKeystrokeMgr->UnadviseKeyEventSink(_tfClientId);
}

BOOL WeaselTSF::_InitPreservedKey() {
  return TRUE;
#if 0
	com_ptr<ITfKeystrokeMgr> pKeystrokeMgr;
	if (_pThreadMgr->QueryInterface(pKeystrokeMgr.GetAddressOf()) != S_OK)
	{
		return FALSE;
	}
	TF_PRESERVEDKEY preservedKeyImeMode;

	/* Define SHIFT ONLY for now */
	preservedKeyImeMode.uVKey = VK_SHIFT;
	preservedKeyImeMode.uModifiers = TF_MOD_ON_KEYUP;

	auto hr = pKeystrokeMgr->PreserveKey(
		_tfClientId,
		GUID_IME_MODE_PRESERVED_KEY,
		&preservedKeyImeMode, L"", 0);
	
	return SUCCEEDED(hr);
#endif
}

void WeaselTSF::_UninitPreservedKey() {}
