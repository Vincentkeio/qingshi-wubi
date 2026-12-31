#include "stdafx.h"
#include "WeaselTSF.h"
#include "CandidateList.h"
#include "QingshiDiag.h"
#include "ResponseParser.h"

#include "EditSession.h"

// Each TSF write request owns its response. The IPC channel is reused by
// every key, focus and caret event, even while the host holds a read lock.
struct PendingResponse {
  std::wstring commit;
  weasel::Config config;
  weasel::Status status;
  std::shared_ptr<weasel::Context> context;
};

class CResponseEditSession final : public CEditSession {
 public:
  CResponseEditSession(WeaselTSF* service, com_ptr<ITfContext> target,
                       std::shared_ptr<PendingResponse> response)
      : CEditSession(service, target), _response(std::move(response)) {}

  STDMETHODIMP DoEditSession(TfEditCookie ec) override {
    // Focus loss or cancellation invalidates an outstanding request, even
    // when the same editor regains focus before the callback arrives.
    if (_pTextService->_pendingResponse.lock() != _response)
      return S_OK;
    _pTextService->_pendingResponse.reset();
    if (!_pTextService->_pThreadMgr || !_pTextService->_keyboardForeground)
      return S_OK;
    if (_pTextService->_IsKeyboardDisabled(_pContext)) {
      _pTextService->_AbortComposition();
      return S_OK;
    }
    return _pTextService->_ApplyResponse(ec, _pContext, *_response);
  }

 private:
  std::shared_ptr<PendingResponse> _response;
};

void WeaselTSF::_UpdateComposition(com_ptr<ITfContext> target) {
  if (!target)
    return;
  std::wstring commit;
  weasel::Config config;
  weasel::Status status = _status;
  auto context = std::make_shared<weasel::Context>();
  weasel::ResponseParser parser(&commit, context.get(), &status, &config,
                                &_cand->style());
  if (!m_client.GetResponseData(std::ref(parser)))
    return;

  _status = status;
  _pEditSessionContext = target;
  auto pending = _pendingResponse.lock();
  const bool waiting = !!pending;
  if (!pending)
    pending = std::make_shared<PendingResponse>();
  // Retain every confirmed character in order, but paint only the latest
  // preedit and candidate list once the editor becomes writable.
  pending->commit += commit;
  pending->status = status;
  pending->config = config;
  pending->context = std::move(context);
  if (waiting)
    return;

  _pendingResponse = pending;
  com_ptr<CResponseEditSession> session;
  session.Attach(new CResponseEditSession(this, target, pending));
  HRESULT result = E_FAIL;
  HRESULT hr = target->RequestEditSession(
      _tfClientId, session, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &result);
  if (FAILED(hr) || FAILED(result)) {
    qingshi::diag::Log(L"edit denied hr=0x%08lX result=0x%08lX", hr, result);
    if (_pendingResponse.lock() == pending)
      _AbortComposition();
  }
}

HRESULT WeaselTSF::_ApplyResponse(TfEditCookie ec, com_ptr<ITfContext> target,
                                  const PendingResponse& response) {
  const auto& context = response.context;
  const auto& commit = response.commit;
  const auto& config = response.config;
  const auto& status = response.status;
  qingshi::diag::Log(
      L"DoEditSession ok=1 composing=%d commit_len=%zu preedit_len=%zu "
      L"cand=%zu",
      status.composing ? 1 : 0, commit.size(),
      context->preedit.str.size(), context->cinfo.candies.size());
  _UpdateLanguageBar(status);
  if (status.composing) {
    _pendingUIContext = context;
    _pendingUIStatus = status;
    _hasPendingUI = true;
  } else {
    _pendingUIContext.reset();
    _hasPendingUI = false;
  }

  bool compositionEnded = false;
  if (!commit.empty()) {
    HRESULT hr = _CommitText(ec, target, commit, !status.composing);
    _committed = hr == S_OK;
    compositionEnded = _committed;
    if (!_committed)
      qingshi::diag::Log(L"CommitText hr=0x%08lX", hr);
  } else {
    _committed = FALSE;
  }
  if (status.composing && (compositionEnded || !_IsComposing())) {
    _StartComposition(ec, target, _fCUASWorkaroundEnabled && !config.inline_preedit);
  } else if (!status.composing && _IsComposing()) {
    _EndComposition(target, true);
  }
  if (_IsComposing() && config.inline_preedit)
    _ShowInlinePreedit(ec, target, context);

  if (_IsComposing() && !compositionEnded)
    _UpdateCompositionWindow(target);
  if (!(status.composing && _IsComposing()))
    _UpdateUI(*context, status);
  return S_OK;
}
