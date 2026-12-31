#include "stdafx.h"
#include "WeaselTSF.h"
#include "CandidateList.h"
#include "QingshiDiag.h"
#include "ResponseParser.h"

STDMETHODIMP WeaselTSF::DoEditSession(TfEditCookie ec) {
  // get commit string from server
  std::wstring commit;
  weasel::Config config;
  auto context = std::make_shared<weasel::Context>();
  weasel::ResponseParser parser(&commit, context.get(), &_status, &config,
                                &_cand->style());

  bool ok = m_client.GetResponseData(std::ref(parser));

  // 每次编辑会话一行，只记长度不记内容：用来区分"按键根本没进输入法"
  // 和"输入法在工作但候选窗没出现"。
  qingshi::diag::Log(
      L"DoEditSession ok=%d composing=%d commit_len=%zu preedit_len=%zu "
      L"cand=%zu",
      ok ? 1 : 0, _status.composing ? 1 : 0, commit.size(),
      context->preedit.str.size(), context->cinfo.candies.size());

  _UpdateLanguageBar(_status);

  bool compositionEnded = false;
  if (ok && _status.composing) {
    _pendingUIContext = context;
    _pendingUIStatus = _status;
    _hasPendingUI = true;
  }
  if (ok) {
    if (!commit.empty()) {
      HRESULT hr = _CommitText(ec, _pEditSessionContext, commit, !_status.composing);
      _committed = hr == S_OK;
      compositionEnded = _committed;
      if (!_committed)
        qingshi::diag::Log(L"CommitText hr=0x%08lX", hr);
    } else {
      _committed = FALSE;
    }
    if (_status.composing && (compositionEnded || !_IsComposing())) {
      _StartComposition(ec, _pEditSessionContext,
                        _fCUASWorkaroundEnabled && !config.inline_preedit);
    } else if (!_status.composing && _IsComposing()) {
      _EndComposition(_pEditSessionContext, true);
    }
    if (_IsComposing() && config.inline_preedit) {
      _ShowInlinePreedit(ec, _pEditSessionContext, context);
    }
  }

  // For a normal update, position the panel before publishing new candidates.
  // After a commit, the replacement composition's extent session flushes the
  // pending UI from _SetCompositionPosition().
  if (ok && _IsComposing() && !compositionEnded)
    _UpdateCompositionWindow(_pEditSessionContext);

  // Wait for the current composition's real text extent before painting new
  // candidates. This avoids one frame at the previous caret position.
  if (!(_status.composing && _IsComposing())) {
    _UpdateUI(*context, _status);
  }

  return S_OK;
}
