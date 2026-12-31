#include "stdafx.h"
#include "WeaselTSF.h"
#include "Compartment.h"
#include "QingshiDiag.h"
#include <functional>

STDMETHODIMP CCompartmentEventSink::QueryInterface(REFIID riid,
                                                   _Outptr_ void** ppvObj) {
  if (ppvObj == nullptr)
    return E_INVALIDARG;

  *ppvObj = nullptr;

  if (IsEqualIID(riid, IID_IUnknown) ||
      IsEqualIID(riid, IID_ITfCompartmentEventSink)) {
    *ppvObj = (CCompartmentEventSink*)this;
  }

  if (*ppvObj) {
    AddRef();
    return S_OK;
  }

  return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CCompartmentEventSink::AddRef() {
  return ++_refCount;
}

STDMETHODIMP_(ULONG) CCompartmentEventSink::Release() {
  LONG cr = --_refCount;

  assert(_refCount >= 0);

  if (_refCount == 0) {
    delete this;
  }

  return cr;
}

STDMETHODIMP CCompartmentEventSink::OnChange(_In_ REFGUID guidCompartment) {
  return _callback ? _callback(guidCompartment) : S_OK;
}

HRESULT CCompartmentEventSink::_Advise(_In_ com_ptr<IUnknown> punk,
                                       _In_ REFGUID guidCompartment) {
  com_ptr<ITfCompartmentMgr> mgr;
  com_ptr<ITfSource> source;
  HRESULT hr = punk->QueryInterface(&mgr);
  if (FAILED(hr))
    return hr;
  hr = mgr->GetCompartment(guidCompartment, &_compartment);
  if (FAILED(hr) || !_compartment)
    return E_FAIL;
  hr = _compartment->QueryInterface(&source);
  if (FAILED(hr))
    return hr;
  return source->AdviseSink(IID_ITfCompartmentEventSink, this, &_cookie);
}

HRESULT CCompartmentEventSink::_Unadvise() {
  _callback = nullptr;
  com_ptr<ITfSource> source;
  HRESULT hr = S_FALSE;
  if (_compartment && _cookie != TF_INVALID_COOKIE &&
      SUCCEEDED(_compartment->QueryInterface(&source)))
    hr = source->UnadviseSink(_cookie);
  _compartment = nullptr;
  _cookie = TF_INVALID_COOKIE;
  return hr;
}

BOOL WeaselTSF::_IsKeyboardDisabled(ITfContext* eventContext) {
  if (!_pThreadMgr)
    return TRUE;

  com_ptr<ITfDocumentMgr> doc;
  com_ptr<ITfContext> context;
  _pThreadMgr->GetFocus(&doc);
  // A key sink can run before the focus notification. Only accept the
  // supplied context if it is still the top of its own document.
  if (!doc && eventContext)
    eventContext->GetDocumentMgr(&doc);
  if (!doc || doc->GetTop(&context) != S_OK || !context ||
      (eventContext && context != eventContext && !context.IsEqualObject(eventContext))) {
    qingshi::diag::Log(L"keyboard state: missing or stale context");
    return TRUE;
  }

  // An empty editor may still accept its first keystroke.
  com_ptr<ITfCompartmentMgr> mgr;
  com_ptr<ITfCompartment> disabled;
  CComVariant value;
  if (SUCCEEDED(context->QueryInterface(&mgr)) &&
      SUCCEEDED(mgr->GetCompartment(GUID_COMPARTMENT_KEYBOARD_DISABLED,
                                    &disabled)) && disabled &&
      disabled->GetValue(&value) == S_OK && value.vt == VT_I4)
    return value.lVal != 0;
  return FALSE;
}

BOOL WeaselTSF::_IsKeyboardOpen() {
  DWORD open = 0;
  return _GetCompartmentDWORD(open, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE) ==
             S_OK && open;
}

void WeaselTSF::_RestoreKeyboardOpen() {
  if (!_keyboardForeground || _isToOpenClose || _writingCompartment || !_pThreadMgr ||
      _IsKeyboardOpen() || _IsKeyboardDisabled())
    return;
  HRESULT hr = _SetCompartmentDWORD(TRUE, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
  qingshi::diag::Log(L"keyboard restore hr=0x%08lX ascii=%d", hr,
                     _status.ascii_mode ? 1 : 0);
}

HRESULT WeaselTSF::_GetCompartmentDWORD(DWORD& value, const GUID guid) {
  value = 0;
  com_ptr<ITfCompartmentMgr> mgr;
  com_ptr<ITfCompartment> compartment;
  if (!_pThreadMgr || FAILED(_pThreadMgr->QueryInterface(&mgr)) ||
      FAILED(mgr->GetCompartment(guid, &compartment)) || !compartment)
    return E_FAIL;
  CComVariant var;
  HRESULT hr = compartment->GetValue(&var);
  if (hr != S_OK)
    return hr;
  if (var.vt != VT_I4)
    return S_FALSE;
  value = var.lVal;
  return S_OK;
}

HRESULT WeaselTSF::_SetCompartmentDWORD(const DWORD& value, const GUID guid) {
  com_ptr<ITfCompartmentMgr> mgr;
  com_ptr<ITfCompartment> compartment;
  if (_writingCompartment || !_pThreadMgr ||
      FAILED(_pThreadMgr->QueryInterface(&mgr)) ||
      FAILED(mgr->GetCompartment(guid, &compartment)) || !compartment)
    return E_FAIL;
  CComVariant var(static_cast<LONG>(value));
  _writingCompartment = true;
  HRESULT hr = compartment->SetValue(_tfClientId, &var);
  _writingCompartment = false;
  return hr;
}

BOOL WeaselTSF::_InitCompartment() {
  using namespace std::placeholders;

  auto callback = std::bind(&WeaselTSF::_HandleCompartment, this, _1);
  _pKeyboardCompartmentSink.Attach(new CCompartmentEventSink(callback));
  HRESULT keyboard = _pKeyboardCompartmentSink->_Advise(
      (IUnknown*)_pThreadMgr, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
  _pConvertionCompartmentSink.Attach(new CCompartmentEventSink(callback));
  HRESULT conversion = _pConvertionCompartmentSink->_Advise(
      (IUnknown*)_pThreadMgr, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION);
  return SUCCEEDED(keyboard) && SUCCEEDED(conversion);
}

void WeaselTSF::_UninitCompartment() {
  if (_pKeyboardCompartmentSink) {
    _pKeyboardCompartmentSink->_Unadvise();
    _pKeyboardCompartmentSink = NULL;
  }
  if (_pConvertionCompartmentSink) {
    _pConvertionCompartmentSink->_Unadvise();
    _pConvertionCompartmentSink = NULL;
  }
}

HRESULT WeaselTSF::_HandleCompartment(REFGUID guidCompartment) {
  if (_writingCompartment || !_pThreadMgr || !_keyboardForeground)
    return S_OK;

  if (IsEqualGUID(guidCompartment, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE)) {
    if (_isToOpenClose) {
      BOOL isOpen = _IsKeyboardOpen();
      if (!isOpen && _pEditSessionContext)
        _AbortComposition();
      _EnableLanguageBar(isOpen);
    } else {
      // Word can restore this thread flag repeatedly while changing documents.
      // It carries no information about the user's Rime ASCII mode.
      if (_IsKeyboardOpen())
        return S_OK;
    }
  } else if (!IsEqualGUID(guidCompartment,
                          GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION)) {
    return S_OK;
  }

  // TSF rejects SetValue on the notifying compartment (E_UNEXPECTED).
  // Coalesce changes and re-read the current state after the callback.
  // Never consume an asynchronous edit's IPC reply here.
  if (!_syncPosted) {
    _EnsureRefreshWindow();
    if (m_refresh_hwnd)
      _syncPosted = !!PostMessageW(m_refresh_hwnd, WM_APP + 2, 0, 0);
  }
  return S_OK;
}
