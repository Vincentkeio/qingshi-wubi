#include "stdafx.h"
#include "WeaselTSF.h"
#include "Compartment.h"
#include "QingshiDiag.h"

static BOOL IsRangeCovered(TfEditCookie ec,
                           ITfRange* pRangeTest,
                           ITfRange* pRangeCover) {
  LONG lResult;

  if (pRangeCover->CompareStart(ec, pRangeTest, TF_ANCHOR_START, &lResult) !=
          S_OK ||
      lResult > 0)
    return FALSE;
  if (pRangeCover->CompareEnd(ec, pRangeTest, TF_ANCHOR_END, &lResult) !=
          S_OK ||
      lResult < 0)
    return FALSE;
  return TRUE;
}

STDMETHODIMP WeaselTSF::OnEndEdit(ITfContext* pContext,
                                  TfEditCookie ecReadOnly,
                                  ITfEditRecord* pEditRecord) {
  BOOL fSelectionChanged;
  IEnumTfRanges* pEnumTextChanges;
  ITfRange* pRange;

  /* did the selection change? */
  if (pEditRecord->GetSelectionStatus(&fSelectionChanged) == S_OK &&
      fSelectionChanged) {
    if (_IsComposing() && _pEditSessionContext == pContext) {
      /* if the caret moves out of composition range, stop the composition */
      TF_SELECTION tfSelection;
      ULONG cFetched;

      if (pContext->GetSelection(ecReadOnly, TF_DEFAULT_SELECTION, 1,
                                 &tfSelection, &cFetched) == S_OK &&
          cFetched == 1) {
        ITfRange* pRangeComposition;
        if (_pComposition->GetRange(&pRangeComposition) == S_OK) {
          if (!IsRangeCovered(ecReadOnly, tfSelection.range, pRangeComposition))
            _AbortComposition();
          pRangeComposition->Release();
        }
        tfSelection.range->Release();
      }
    }
  }

  /* text modification? */
  if (pEditRecord->GetTextAndPropertyUpdates(TF_GTP_INCL_TEXT, NULL, 0,
                                             &pEnumTextChanges) == S_OK) {
    if (pEnumTextChanges->Next(1, &pRange, NULL) == S_OK) {
      pRange->Release();
    }
    pEnumTextChanges->Release();
  }
  return S_OK;
}

STDMETHODIMP WeaselTSF::OnLayoutChange(ITfContext* pContext,
                                       TfLayoutCode lcode,
                                       ITfContextView* pContextView) {
  if (!_IsComposing())
    return S_OK;

  if (pContext != _pTextEditSinkContext)
    return S_OK;

  if (lcode == TF_LC_CHANGE)
    _UpdateCompositionWindow(pContext);
  return S_OK;
}

void WeaselTSF::_LeavePreviousContext(ITfContext* next) {
  if (!_pEditSessionContext || _pEditSessionContext == next ||
      (next && _pEditSessionContext.IsEqualObject(next)))
    return;
  // An editor can change document without the thread losing focus.
  // Retire its partial code before processing any input in the next field.
  _ResetKeyState();
  qingshi::diag::Log(L"leave editor composing=%d pending=%d",
                     _status.composing, !_pendingResponse.expired());
  if (_status.composing || _IsComposing() || !_pendingResponse.expired())
    _AbortComposition();
  _pEditSessionContext.Release();
}

BOOL WeaselTSF::_InitTextEditSink(com_ptr<ITfDocumentMgr> pDocMgr) {
  com_ptr<ITfSource> pSource;
  BOOL fRet;

  com_ptr<ITfContext> top;
  if (pDocMgr && pDocMgr->GetTop(&top) != S_OK)
    top.Release();
  _LeavePreviousContext(top);
  if (_pTextEditSinkContext == top ||
      (top && _pTextEditSinkContext && _pTextEditSinkContext.IsEqualObject(top)))
    return TRUE;

  _ResetKeyState();
  if (_pTextEditSinkContext &&
      SUCCEEDED(_pTextEditSinkContext->QueryInterface(&pSource))) {
    if (_dwTextEditSinkCookie != TF_INVALID_COOKIE)
      pSource->UnadviseSink(_dwTextEditSinkCookie);
    if (_dwTextLayoutSinkCookie != TF_INVALID_COOKIE)
      pSource->UnadviseSink(_dwTextLayoutSinkCookie);
  }
  _dwTextEditSinkCookie = _dwTextLayoutSinkCookie = TF_INVALID_COOKIE;
  if (_disabledSink) {
    _disabledSink->_Unadvise();
    _disabledSink.Release();
  }
  _pTextEditSinkContext = top;
  if (!top)
    return TRUE;

  _disabledSink.Attach(new CCompartmentEventSink([this](REFGUID) {
    if (_pTextEditSinkContext && _IsKeyboardDisabled(_pTextEditSinkContext)) {
      _ResetKeyState();
      if (_status.composing || _IsComposing() || !_pendingResponse.expired())
        _AbortComposition();
    }
    return S_OK;
  }));
  _disabledSink->_Advise((IUnknown*)top, GUID_COMPARTMENT_KEYBOARD_DISABLED);

  fRet = FALSE;

  pSource.Release();

  if (_pTextEditSinkContext->QueryInterface(IID_ITfSource, (void**)&pSource) ==
      S_OK) {
    if (pSource->AdviseSink(IID_ITfTextEditSink, (ITfTextEditSink*)this,
                            &_dwTextEditSinkCookie) == S_OK)
      fRet = TRUE;
    else
      _dwTextEditSinkCookie = TF_INVALID_COOKIE;
    if (pSource->AdviseSink(IID_ITfTextLayoutSink, (ITfTextLayoutSink*)this,
                            &_dwTextLayoutSinkCookie) == S_OK) {
      fRet = TRUE;
    } else
      _dwTextLayoutSinkCookie = TF_INVALID_COOKIE;
  }
  return fRet;
}
