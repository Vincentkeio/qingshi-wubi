#include "stdafx.h"
#include "../../include/QingshiCaretGeometry.h"
#include "WeaselTSF.h"
#include "EditSession.h"
#include "QingshiDiag.h"
#include "ResponseParser.h"
#include "CandidateList.h"

/* Start Composition */
class CStartCompositionEditSession : public CEditSession {
 public:
  CStartCompositionEditSession(com_ptr<WeaselTSF> pTextService,
                               com_ptr<ITfContext> pContext,
                               BOOL fCUASWorkaroundEnabled)
      : CEditSession(pTextService, pContext) {
    _fCUASWorkaroundEnabled = fCUASWorkaroundEnabled;
  }

  /* ITfEditSession */
  STDMETHODIMP DoEditSession(TfEditCookie ec);

 private:
  BOOL _fCUASWorkaroundEnabled;
};

STDMETHODIMP CStartCompositionEditSession::DoEditSession(TfEditCookie ec) {
  HRESULT hr = E_FAIL;
  com_ptr<ITfInsertAtSelection> pInsertAtSelection;
  com_ptr<ITfRange> pRangeComposition;
  if (_pContext->QueryInterface(IID_ITfInsertAtSelection,
                                (LPVOID*)&pInsertAtSelection) != S_OK)
    return hr;
  if (pInsertAtSelection->InsertTextAtSelection(ec, TF_IAS_QUERYONLY, NULL, 0,
                                                &pRangeComposition) != S_OK)
    return hr;

  com_ptr<ITfContextComposition> pContextComposition;
  com_ptr<ITfComposition> pComposition;
  if (_pContext->QueryInterface(IID_ITfContextComposition,
                                (LPVOID*)&pContextComposition) != S_OK)
    return hr;
  if ((pContextComposition->StartComposition(
           ec, pRangeComposition, _pTextService, &pComposition) == S_OK) &&
      (pComposition != NULL)) {
    _pTextService->_SetComposition(pComposition);

    /* set selection */
    TF_SELECTION tfSelection;
    pRangeComposition->Collapse(ec, TF_ANCHOR_END);
    tfSelection.range = pRangeComposition;
    tfSelection.style.ase = TF_AE_NONE;
    tfSelection.style.fInterimChar = FALSE;
    _pContext->SetSelection(ec, 1, &tfSelection);

    // The old composition's range is still visible while its asynchronous
    // end session is pending. Position only after the new composition has
    // actually been created, not from the response handler's stale range.
    _pTextService->_UpdateCompositionWindow(_pContext);
    // Some TSF hosts (including the Explorer search box) reject the edit
    // session when a successfully-created composition is reported as E_FAIL.
    hr = S_OK;
  }

  return hr;
}

void WeaselTSF::_StartComposition(TfEditCookie ec, com_ptr<ITfContext> pContext,
                                  BOOL fCUASWorkaroundEnabled) {
  // The response handler already owns a write lock. A second asynchronous
  // request could create this composition after the following commit.
  CStartCompositionEditSession start(this, pContext, fCUASWorkaroundEnabled);
  _cand->StartUI();
  HRESULT hr = start.DoEditSession(ec);
  if (FAILED(hr))
    qingshi::diag::Log(L"StartComposition hr=0x%08lX", hr);
}

/* End Composition */
// Only erase the exact inline text we wrote. The editor can change the
// range while an asynchronous cancellation is waiting for write access.
static void ClearMatchingPreedit(TfEditCookie ec, ITfComposition* composition,
                                 const std::wstring& expected) {
  if (expected.empty() || !composition)
    return;
  com_ptr<ITfRange> range;
  if (composition->GetRange(&range) != S_OK || !range)
    return;
  std::wstring actual(expected.size() + 1, L'\0');
  ULONG read = 0;
  if (range->GetText(ec, 0, &actual[0], static_cast<ULONG>(actual.size()),
                     &read) != S_OK ||
      read != expected.size() || actual.compare(0, read, expected) != 0)
    return;
  HRESULT hr = range->SetText(ec, 0, L"", 0);
  if (FAILED(hr))
    qingshi::diag::Log(L"preedit cleanup hr=0x%08lX", hr);
}

class CEndCompositionEditSession : public CEditSession {
 public:
  CEndCompositionEditSession(com_ptr<WeaselTSF> pTextService,
                             com_ptr<ITfContext> pContext,
                             com_ptr<ITfComposition> pComposition,
                             std::wstring preedit = {})
      : CEditSession(pTextService, pContext),
        _pComposition(pComposition), _preedit(std::move(preedit)) {}

  /* ITfEditSession */
  STDMETHODIMP DoEditSession(TfEditCookie ec);

 private:
  com_ptr<ITfComposition> _pComposition;
  std::wstring _preedit;
};

STDMETHODIMP CEndCompositionEditSession::DoEditSession(TfEditCookie ec) {
  /* Clear the dummy text we set before, if any. */
  if (_pComposition == nullptr)
    return S_OK;
  // Avoid null pointer dereference
  if (!_pTextService || !_pContext)
    return S_OK;

  // A delayed end can run after a replacement composition has started.
  if (_pTextService->_IsCurrentComposition(_pComposition))
    _pTextService->_ClearCompositionDisplayAttributes(ec, _pContext);

  ClearMatchingPreedit(ec, _pComposition, _preedit);

  // Drop ownership before EndComposition(). Some applications notify
  // OnCompositionTerminated synchronously while the old composition ends.
  // Keeping it as the current composition makes that normal notification
  // look like an external abort and can clear a new Rime composition during
  // auto-commit.
  if (_pTextService && _pTextService->_IsCurrentComposition(_pComposition))
    _pTextService->_FinalizeComposition();
  _pComposition->EndComposition(ec);
  return S_OK;
}

void WeaselTSF::_EndComposition(com_ptr<ITfContext> pContext,
                                BOOL clear,
                                BOOL endUI) {
  CEndCompositionEditSession* pEditSession;
  HRESULT hr;
  com_ptr<ITfComposition> pComposition = _pComposition;

  if (endUI)
    _cand->EndUI();
  if (!pContext || !pComposition)
    return;
  if ((pEditSession = new CEndCompositionEditSession(
           this, pContext, pComposition, clear ? _inlinePreedit : std::wstring())) != NULL) {
    pContext->RequestEditSession(_tfClientId, pEditSession,
                                 TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &hr);
    pEditSession->Release();
    // A deferred cleanup owns its original range. Never reuse that
    // composition with a different context's edit cookie.
    if (_IsCurrentComposition(pComposition))
      _FinalizeComposition();
  }
}

/* Get Text Extent */
class CGetTextExtentEditSession : public CEditSession {
 public:
  CGetTextExtentEditSession(com_ptr<WeaselTSF> pTextService,
                            com_ptr<ITfContext> pContext,
                            com_ptr<ITfContextView> pContextView,
                            com_ptr<ITfComposition> pComposition,
                            bool enhancedPosition)
      : CEditSession(pTextService, pContext) {
    _pContextView = pContextView;
    _pComposition = pComposition;
    _enhancedPosition = enhancedPosition;
  }

  /* ITfEditSession */
  STDMETHODIMP DoEditSession(TfEditCookie ec);

 private:
  com_ptr<ITfContextView> _pContextView;
  com_ptr<ITfComposition> _pComposition;
  bool _enhancedPosition;
};

STDMETHODIMP CGetTextExtentEditSession::DoEditSession(TfEditCookie ec) {
  if (!_pTextService->_GetThreadMgr() ||
      (_pComposition && !_pTextService->_IsCurrentComposition(_pComposition)) ||
      _pTextService->_IsKeyboardDisabled(_pContext))
    return S_OK;
  // An asynchronous edit session can complete while the snipping overlay owns
  // focus. Never interpret that overlay as the text field's coordinate origin.
  HWND foreground = ::GetForegroundWindow();
  HWND owner = nullptr;
  _pContextView->GetWnd(&owner);
  if (!owner)
    owner = foreground;
  if (!owner || !foreground)
    return S_OK;
  if (::GetAncestor(owner, GA_ROOT) != ::GetAncestor(foreground, GA_ROOT))
    return S_OK;
  RECT client{};
  if (!::GetClientRect(owner, &client))
    return S_OK;
  POINT corners[2]{{client.left, client.top}, {client.right, client.bottom}};
  ::ClientToScreen(owner, &corners[0]);
  ::ClientToScreen(owner, &corners[1]);
  client = {corners[0].x, corners[0].y, corners[1].x, corners[1].y};

  // XAML / 搜索框这类宿主常把 TSF view 挂在一个代理窗口上：view 的 HWND 只是
  // 顶层窗口里的一小块，真正的插入点坐标落在它的 client 矩形之外。此时按顶层
  // 窗口再校验一次，避免把有效插入点误判成"不可用"而放弃定位。
  RECT root_client = client;
  HWND root = ::GetAncestor(owner, GA_ROOT);
  if (root && root != owner) {
    RECT root_rect{};
    if (::GetWindowRect(root, &root_rect) &&
        root_rect.right > root_rect.left && root_rect.bottom > root_rect.top)
      root_client = root_rect;
  }
  const auto caret_usable = [&](const RECT& rc) {
    return qingshi::UsableCaret(rc, client) ||
           qingshi::UsableCaret(rc, root_client);
  };

  TF_SELECTION selection{};
  ULONG count = 0;
  if (FAILED(_pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &count)) ||
      count != 1 || !selection.range)
    return E_FAIL;
  com_ptr<ITfRange> selection_range;
  selection_range.Attach(selection.range);
  com_ptr<ITfRange> range;
  if (_pComposition && _pComposition->GetRange(&range) == S_OK)
    range->Collapse(ec, TF_ANCHOR_START);
  else
    range = selection_range;

  RECT caret{};
  BOOL clipped = FALSE;
  bool valid = _pContextView->GetTextExt(ec, range, &caret, &clipped) == S_OK &&
               caret_usable(caret);
  if (!valid) {
    GUITHREADINFO info{sizeof(info)};
    DWORD thread = ::GetWindowThreadProcessId(owner, nullptr);
    if (::GetGUIThreadInfo(thread, &info) && info.hwndCaret &&
        ::GetAncestor(info.hwndCaret, GA_ROOT) == ::GetAncestor(owner, GA_ROOT)) {
      POINT top_left{info.rcCaret.left, info.rcCaret.top};
      POINT bottom_right{info.rcCaret.right, info.rcCaret.bottom};
      ::ClientToScreen(info.hwndCaret, &top_left);
      ::ClientToScreen(info.hwndCaret, &bottom_right);
      caret = {top_left.x, top_left.y, bottom_right.x, bottom_right.y};
      valid = caret_usable(caret);
    }
  }
  if (!valid) {
    // 没有插入点信息（无 HWND 光标、GetTextExt 失败）时，用视图自身的屏幕矩形
    // 兜底：候选窗落在输入区下方，总比画到屏幕左上角或干脆不出现要好。
    RECT view_rect{};
    if (_pContextView->GetScreenExt(&view_rect) == S_OK &&
        view_rect.right > view_rect.left && view_rect.bottom > view_rect.top &&
        view_rect.bottom - view_rect.top <= 4096) {
      // 高度必须非零：_SetCompositionPosition 会把 top == bottom 当成
      // CUAS 坐标失效的判据，直接丢弃这次定位。
      LONG height = view_rect.bottom - view_rect.top;
      if (height > 24)
        height = 24;
      caret = {view_rect.left, view_rect.bottom - height, view_rect.left,
               view_rect.bottom};
      valid = true;
      qingshi::diag::Log(L"caret fallback=view-ext rect=(%ld,%ld,%ld,%ld)",
                         view_rect.left, view_rect.top, view_rect.right,
                         view_rect.bottom);
    }
  }
  qingshi::diag::Log(
      L"caret attempt view=%s valid=%d caret=(%ld,%ld,%ld,%ld) "
      L"client=(%ld,%ld,%ld,%ld) root=(%ld,%ld,%ld,%ld)",
      qingshi::diag::DescribeWindow(owner).c_str(), valid ? 1 : 0, caret.left,
      caret.top, caret.right, caret.bottom, client.left, client.top,
      client.right, client.bottom, root_client.left, root_client.top,
      root_client.right, root_client.bottom);
  if (valid)
    _pTextService->_SetCompositionPosition(caret);
  // When neither API has a valid caret yet, retain the last valid position and
  // let the next layout/key event retry. Never manufacture a window-corner caret.
  return S_OK;
}

/* Composition Window Handling */
BOOL WeaselTSF::_UpdateCompositionWindow(com_ptr<ITfContext> pContext) {
  com_ptr<ITfContextView> pContextView;
  if (!pContext || pContext->GetActiveView(&pContextView) != S_OK || !pContextView)
    return FALSE;
  com_ptr<CGetTextExtentEditSession> pEditSession;
  pEditSession.Attach(
      new CGetTextExtentEditSession(this, pContext, pContextView, _pComposition,
                                    _cand->style().enhanced_position));
  if (pEditSession == NULL) {
    return FALSE;
  }
  HRESULT hr = E_FAIL;
  return SUCCEEDED(pContext->RequestEditSession(
             _tfClientId, pEditSession, TF_ES_ASYNCDONTCARE | TF_ES_READ, &hr)) &&
         SUCCEEDED(hr);
}

void WeaselTSF::_SetCompositionPosition(const RECT& rc) {
  /* Test if rect is valid.
   * If it is invalid during CUAS test, we need to apply CUAS workaround */
  if (!_fCUASWorkaroundTested) {
    _fCUASWorkaroundTested = TRUE;
    if (rc.top == rc.bottom) {
      _fCUASWorkaroundEnabled = TRUE;
      return;
    }
  }
  RECT _rc;
  _rc.left = _rc.right = rc.left;
  _rc.top = _rc.bottom = rc.bottom;
  m_client.UpdateInputPosition(rc);
  _cand->UpdateInputPosition(rc);
  _FlushPendingUI();
}

void WeaselTSF::_FlushPendingUI() {
  if (!_hasPendingUI || !_pendingUIContext)
    return;
  auto context = std::move(_pendingUIContext);
  auto status = _pendingUIStatus;
  _hasPendingUI = false;
  _UpdateUI(*context, status);
}

/* Inline Preedit */
HRESULT WeaselTSF::_ShowInlinePreedit(
    TfEditCookie ec, com_ptr<ITfContext> pContext,
    const std::shared_ptr<weasel::Context> context) {
  const auto& preedit = context->preedit.str;
  com_ptr<ITfComposition> composition = _pComposition;

  com_ptr<ITfRange> pRangeComposition;
  if (_pComposition == nullptr)
    return E_FAIL;
  if ((_pComposition->GetRange(&pRangeComposition)) != S_OK)
    return E_FAIL;

  if ((pRangeComposition->SetText(ec, 0, preedit.c_str(),
                                  static_cast<LONG>(preedit.length()))) != S_OK)
    return E_FAIL;

  if (!_IsCurrentComposition(composition))
    return S_FALSE;
  _inlinePreedit = preedit;

  /* TODO: Check the availability and correctness of these values */
  int sel_cursor = -1;
  for (size_t i = 0; i < context->preedit.attributes.size(); i++) {
    if (context->preedit.attributes.at(i).type == weasel::HIGHLIGHTED) {
      sel_cursor = context->preedit.attributes.at(i).range.cursor;
      break;
    }
  }

  _SetCompositionDisplayAttributes(ec, pContext, pRangeComposition);

  /* Set caret */
  LONG cch;
  TF_SELECTION tfSelection;
  if (sel_cursor < 0) {
    pRangeComposition->Collapse(ec, TF_ANCHOR_END);
  } else {
    pRangeComposition->Collapse(ec, TF_ANCHOR_START);
    pRangeComposition->ShiftStart(ec, sel_cursor, &cch, NULL);
  }
  tfSelection.range = pRangeComposition;
  tfSelection.style.ase = TF_AE_NONE;
  tfSelection.style.fInterimChar = FALSE;
  pContext->SetSelection(ec, 1, &tfSelection);

  return S_OK;
}

// Use the write lock already granted to DoEditSession. Word may have
// terminated the empty preedit range before the user chose a candidate.
HRESULT WeaselTSF::_CommitText(TfEditCookie ec, com_ptr<ITfContext> context,
                               const std::wstring& text, bool endUI) {
  if (!context || text.empty())
    return E_INVALIDARG;
  com_ptr<ITfComposition> composition = _pComposition;
  com_ptr<ITfRange> range;
  HRESULT hr;
  const LONG length = static_cast<LONG>(text.size());
  if (composition) {
    hr = composition->GetRange(&range);
    if (FAILED(hr) || !range)
      return FAILED(hr) ? hr : E_FAIL;
    _inlinePreedit.clear();
    hr = range->SetText(ec, 0, text.c_str(), length);
  } else {
    com_ptr<ITfInsertAtSelection> insert;
    hr = context->QueryInterface(&insert);
    if (FAILED(hr))
      return hr;
    hr = insert->InsertTextAtSelection(ec, 0, text.c_str(), length, &range);
  }
  // Never retry a completed write if the host refuses to move the caret.
  if (hr != S_OK)
    return hr;
  if (range && SUCCEEDED(range->Collapse(ec, TF_ANCHOR_END))) {
    TF_SELECTION selection{range, {TF_AE_NONE, FALSE}};
    context->SetSelection(ec, 1, &selection);
  }
  if (composition && _IsCurrentComposition(composition)) {
    CEndCompositionEditSession end(this, context, composition);
    end.DoEditSession(ec);
  }
  if (endUI)
    _cand->EndUI();
  return S_OK;
}

/* Composition State */
STDMETHODIMP WeaselTSF::OnCompositionTerminated(TfEditCookie ecWrite,
                                                ITfComposition* pComposition) {
  // NOTE:
  // This will be called when an edit session ended up with an empty composition
  // string, Even if it is closed normally. Silly M$.

  // EndComposition() may generate this callback for the composition we just
  // closed. Only an active, matching composition is an external termination.
  if (!_IsCurrentComposition(pComposition))
    return S_OK;

  // A host may terminate the empty TSF composition used for a non-inline
  // preedit. Keep Rime's composing state; the next key will create a fresh
  // TSF composition. Only an inactive Rime session should be aborted here.
  if (_status.composing) {
    // A host can terminate an inline composition without removing its text.
    // Preserve changed text and never clear a selection outside our range.
    std::wstring expected;
    expected.swap(_inlinePreedit);
    _FinalizeComposition();
    ClearMatchingPreedit(ecWrite, pComposition, expected);
    return S_OK;
  }

  _AbortComposition();
  return S_OK;
}

void WeaselTSF::_AbortComposition(bool clear) {
  m_client.ClearComposition();
  _status.composing = false;
  _pendingResponse.reset();
  _hasPendingUI = false;
  _pendingUIContext.reset();
  if (_IsComposing()) {
    _EndComposition(_pEditSessionContext, clear);
  } else {
    // The host may terminate the TSF composition before focus-loss cleanup.
    // End the candidate UI even when the composition pointer is already gone.
    _cand->EndUI();
  }
  _committed = TRUE;
  _cand->Destroy();
}

void WeaselTSF::_FinalizeComposition() {
  _inlinePreedit.clear();
  _pComposition = nullptr;
}

void WeaselTSF::_SetComposition(com_ptr<ITfComposition> pComposition) {
  _inlinePreedit.clear();
  _pComposition = pComposition;
}

BOOL WeaselTSF::_IsComposing() {
  return _pComposition != NULL;
}

BOOL WeaselTSF::_IsCurrentComposition(ITfComposition* pComposition) {
  return _pComposition != nullptr && _pComposition == pComposition;
}
