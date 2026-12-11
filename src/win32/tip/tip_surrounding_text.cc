// Copyright 2010-2021, Google Inc.
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are
// met:
//
//     * Redistributions of source code must retain the above copyright
// notice, this list of conditions and the following disclaimer.
//     * Redistributions in binary form must reproduce the above
// copyright notice, this list of conditions and the following disclaimer
// in the documentation and/or other materials provided with the
// distribution.
//     * Neither the name of Google Inc. nor the names of its
// contributors may be used to endorse or promote products derived from
// this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
// A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
// OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
// LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
// DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
// THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
// (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

#include "win32/tip/tip_surrounding_text.h"

#include <msctf.h>
#include <inputscope.h>
#include <wil/com.h>
#include <windows.h>

#include <cstddef>
#include <cstring>
#include <memory>
#include <vector>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/win32/com.h"
#include "base/win32/wide_char.h"
#include "win32/base/imm_reconvert_string.h"
#include "win32/tip/tip_composition_util.h"
#include "win32/tip/tip_dll_module.h"
#include "win32/tip/tip_range_util.h"
#include "win32/tip/tip_text_service.h"
#include "win32/tip/tip_transitory_extension.h"

namespace mozc {
namespace win32 {
namespace tsf {

ContextAiScopePolicy ClassifyContextAiScopes(
    bool scope_readable, std::span<const InputScope> scopes) {
  if (!scope_readable) return ContextAiScopePolicy::kUnavailable;
  if (scopes.empty()) return ContextAiScopePolicy::kDefault;
  bool composition_only = false;
  for (const InputScope scope : scopes) {
    switch (scope) {
      case IS_PASSWORD:
      case IS_PRIVATE:
      case IS_NUMERIC_PASSWORD:
      case IS_NUMERIC_PIN:
      case IS_ALPHANUMERIC_PIN:
      case IS_ALPHANUMERIC_PIN_SET:
        return ContextAiScopePolicy::kProtected;
      case IS_DEFAULT:
      case IS_HIRAGANA:
      case IS_TEXT:
      case IS_CHAT:
      case IS_CHAT_WITHOUT_EMOJI:
        break;
      default:
        composition_only = true;
        break;
    }
  }
  return composition_only ? ContextAiScopePolicy::kCompositionOnly
                          : ContextAiScopePolicy::kPlainText;
}

bool CanReadContextAiPrefix(ContextAiScopePolicy selection_policy,
                            ContextAiScopePolicy composition_policy) {
  using Policy = ContextAiScopePolicy;
  if (selection_policy == Policy::kProtected ||
      composition_policy == Policy::kProtected ||
      selection_policy == Policy::kCompositionOnly ||
      composition_policy == Policy::kCompositionOnly) {
    return false;
  }
  // Keep the original default selection path. To recover from an inaccessible
  // selection, require an explicit natural-language scope on the owned range.
  return selection_policy == Policy::kDefault ||
         selection_policy == Policy::kPlainText ||
         composition_policy == Policy::kPlainText;
}

namespace {

constexpr int kMaxSurroundingLength = 20;
constexpr int kMaxCharacterLength = 1024 * 1024;

ContextAiScopePolicy ReadContextAiScope(ITfRange* range,
                                        TfEditCookie edit_cookie) {
  if (!range) return ContextAiScopePolicy::kUnavailable;
  std::vector<InputScope> scopes;
  const HRESULT hr = TipRangeUtil::GetInputScopes(range, edit_cookie, &scopes);
  return ClassifyContextAiScopes(SUCCEEDED(hr), scopes);
}

constexpr LONG kContextAiPrefixLimit = 120;


void TraceSplitFixture(const char* fixed) {
  WCHAR path[MAX_PATH];
  constexpr WCHAR name[] = L"mozc-ci-split-context-guard.txt";
  const DWORD len = ::GetTempPathW(MAX_PATH, path);
  if (!len || len + ARRAYSIZE(name) > MAX_PATH) return;
  for (size_t i = 0; i < ARRAYSIZE(name); ++i) path[len + i] = name[i];
  HANDLE file = ::CreateFileW(path, FILE_APPEND_DATA,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return;
  DWORD written = 0;
  ::WriteFile(file, fixed, static_cast<DWORD>(std::strlen(fixed)), &written,
              nullptr);
  ::WriteFile(file, "\n", 1, &written, nullptr);
  ::CloseHandle(file);
}

bool IsFocusedKeyContext(ITfThreadMgr* manager, ITfContext* original) {
  wil::com_ptr_nothrow<ITfDocumentMgr> document;
  wil::com_ptr_nothrow<ITfContext> top;
  if (!manager || FAILED(manager->GetFocus(&document)) || !document ||
      FAILED(document->GetTop(&top)) || !top) return false;
  const auto identity = ComQuery<IUnknown>(original);
  return identity && ComQuery<IUnknown>(top.get()).get() == identity.get();
}

HWND ViewWindow(ITfContext* context) {
  wil::com_ptr_nothrow<ITfContextView> view;
  HWND hwnd = nullptr;
  if (SUCCEEDED(context->GetActiveView(&view)) && view &&
      SUCCEEDED(view->GetWnd(&hwnd))) {
    return hwnd;
  }
  return nullptr;
}

// Only the edit control which owns keyboard focus may use a split TSF
// context. Never accept a top-level window shared by multiple fields.
bool IsFocusedPlainEditControl(HWND hwnd) {
  if (hwnd) TraceSplitFixture(hwnd == ::GetFocus() ? "hwnd-focus-match" : "hwnd-focus-different");
  if (!hwnd || hwnd != ::GetFocus() ||
      ::GetWindowThreadProcessId(hwnd, nullptr) != ::GetCurrentThreadId()) {
    return false;
  }
  WCHAR name[64] = {};
  const UINT n = ::RealGetWindowClassW(hwnd, name, ARRAYSIZE(name));
  if (n == 0 || n >= ARRAYSIZE(name) - 1) return false;
  const std::wstring_view klass(name, n);
  TraceSplitFixture(klass == L"Edit" ? "native-edit" : "non-edit-class");
  if (klass != L"Edit" && klass != L"RichEdit20W" &&
      klass != L"RICHEDIT50W" && klass != L"RichEditD2DPT") {
    return false;
  }
  const LONG_PTR style = ::GetWindowLongPtrW(hwnd, GWL_STYLE);
  constexpr LONG_PTR kRequired = WS_CHILD | ES_MULTILINE;
  TraceSplitFixture((style & kRequired) == kRequired &&
        (style & (ES_PASSWORD | ES_READONLY)) == 0 ? "style-eligible" : "style-ineligible");
  if ((style & kRequired) != kRequired ||
      (style & (ES_PASSWORD | ES_READONLY)) != 0) {
    return false;
  }
  return true;
}

class KeyCompositionProbe final : public TipComImplements<ITfEditSession> {
 public:
  explicit KeyCompositionProbe(ITfContext* context) : context_(context) {}
  bool owned() const { return owned_; }
  ContextAiScopePolicy scope() const { return scope_; }

 private:
  STDMETHODIMP DoEditSession(TfEditCookie cookie) override {
    const auto composition =
        TipCompositionUtil::GetCompositionView(context_, cookie);
    wil::com_ptr_nothrow<ITfRange> range;
    if (composition && SUCCEEDED(composition->GetRange(&range)) && range) {
      owned_ = true;
      scope_ = ReadContextAiScope(range.get(), cookie);
    }
    return S_OK;
  }
  ITfContext* const context_;
  bool owned_ = false;
  ContextAiScopePolicy scope_ = ContextAiScopePolicy::kUnavailable;
};

// In the transitory case the editor owns committed text while the original
// key context owns the composition. Verify the insertion point independently
// under the editor's read cookie; never transfer a range between contexts.
wil::com_ptr_nothrow<ITfRange> VerifiedEditorAnchor(
    ITfContext* context, TfEditCookie cookie, ITfRange* selection,
    ContextAiScopePolicy selection_scope, bool* protected_scope) {
  using Policy = ContextAiScopePolicy;
  TraceSplitFixture(selection ? "editor-selection-present" : "editor-selection-absent");
  TraceSplitFixture(selection_scope == Policy::kDefault ? "editor-scope-default" :
                    selection_scope == Policy::kPlainText ? "editor-scope-plain" : "editor-scope-excluded");
  if (!selection || (selection_scope != Policy::kDefault &&
                     selection_scope != Policy::kPlainText)) {
    return nullptr;
  }
  BOOL empty = FALSE;
  if (FAILED(selection->IsEmpty(cookie, &empty)) || !empty) {
    TraceSplitFixture("selection-not-collapsed");
    return nullptr;
  }

  auto inserter = ComQuery<ITfInsertAtSelection>(context);
  wil::com_ptr_nothrow<ITfRange> insertion;
  if (!inserter || FAILED(inserter->InsertTextAtSelection(
                       cookie, TF_IAS_QUERYONLY, L"", 0, &insertion)) ||
      !insertion) {
    TraceSplitFixture("query-failed");
    return nullptr;
  }
  const auto scope = ReadContextAiScope(insertion.get(), cookie);
  if (scope == Policy::kProtected) *protected_scope = true;
  if (scope != Policy::kDefault && scope != Policy::kPlainText) {
    TraceSplitFixture("query-scope-excluded");
    return nullptr;
  }
  LONG order = 0;
  empty = FALSE;
  if (FAILED(insertion->IsEmpty(cookie, &empty)) || !empty ||
      FAILED(insertion->CompareStart(cookie, selection, TF_ANCHOR_START,
                                    &order)) || order != 0) {
    TraceSplitFixture("query-boundary-mismatch");
    return nullptr;
  }
  TraceSplitFixture("query-anchor-verified");
  return insertion;
}


class SurroudingTextUpdater final : public TipComImplements<ITfEditSession> {
 public:
  SurroudingTextUpdater(wil::com_ptr_nothrow<ITfContext> context,
                        bool move_anchor, bool include_context_ai = false,
                        HWND split_editor = nullptr)
      : context_(std::move(context)), move_anchor_(move_anchor),
        include_context_ai_(include_context_ai), split_editor_(split_editor) {}

  const TipSurroundingTextInfo& result() const { return result_; }

 private:
  STDMETHODIMP DoEditSession(TfEditCookie edit_cookie) override {
    auto composition =
        TipCompositionUtil::GetCompositionView(context_.get(), edit_cookie);
    result_.in_composition = !!composition;

    wil::com_ptr_nothrow<ITfRange> selected_range;
    HRESULT result = TipRangeUtil::GetDefaultSelection(
        context_.get(), edit_cookie, &selected_range, nullptr);
    if (SUCCEEDED(result) && !selected_range) result = E_FAIL;
    const TF_HALTCOND halt_cond = {nullptr, TF_ANCHOR_START, TF_HF_OBJECT};
    if (include_context_ai_ && !move_anchor_) {
      wil::com_ptr_nothrow<ITfRange> prefix;
      if (composition && FAILED(composition->GetRange(&prefix))) {
        prefix.reset();
      }
      const auto selection_policy = ReadContextAiScope(
          SUCCEEDED(result) ? selected_range.get() : nullptr, edit_cookie);
      const auto composition_policy =
          ReadContextAiScope(prefix.get(), edit_cookie);
      result_.context_ai_protected =
          selection_policy == ContextAiScopePolicy::kProtected ||
          composition_policy == ContextAiScopePolicy::kProtected;
      bool verified_split_anchor = false;
      if (!composition && IsFocusedPlainEditControl(split_editor_)) {
        prefix = VerifiedEditorAnchor(context_.get(), edit_cookie,
                                      selected_range.get(), selection_policy,
                                      &result_.context_ai_protected);
        verified_split_anchor = !!prefix;
      }
      LONG shifted = 0;
      if (prefix && (!verified_split_anchor ||
                     (ViewWindow(context_.get()) == split_editor_ &&
                      IsFocusedPlainEditControl(split_editor_))) &&
          (verified_split_anchor ||
                     CanReadContextAiPrefix(selection_policy, composition_policy)) &&
          SUCCEEDED(prefix->Collapse(edit_cookie, TF_ANCHOR_START)) &&
          SUCCEEDED(prefix->ShiftStart(edit_cookie, -kContextAiPrefixLimit,
                                       &shifted, &halt_cond))) {
        std::wstring candidate;
        if (SUCCEEDED(TipRangeUtil::GetText(prefix.get(), edit_cookie, &candidate)) &&
            candidate.size() <= static_cast<size_t>(kContextAiPrefixLimit)) {
          if (verified_split_anchor) {
            constexpr std::wstring_view kFixture =
                L"\u53CD\u5BFE\u5074\u306B\u3082";
            TraceSplitFixture(candidate.ends_with(kFixture)
                                  ? "split-prefix-is-fixture"
                                  : candidate.empty() ? "split-prefix-empty" :
                                                        "split-prefix-other");
          }
          result_.context_ai_preceding_text = std::move(candidate);
          result_.has_context_ai_preceding_text = true;
        }
      }
    }

    if (FAILED(result)) {
      // A reliable composition anchor can provide AI context even if an
      // editor does not expose an independent selection range.
      return (result_.has_context_ai_preceding_text || result_.context_ai_protected)
                 ? S_OK
                 : result;
    }

    result = TipRangeUtil::GetText(selected_range.get(), edit_cookie,
                                   &result_.selected_text);
    result_.has_selected_text = SUCCEEDED(result);
    if (move_anchor_) {
      result = TipRangeUtil::SetSelection(context_.get(), edit_cookie,
                                          selected_range.get(), TF_AE_START);
      if (FAILED(result)) return result;
    }

    {
      wil::com_ptr_nothrow<ITfRange> preceding_range;
      LONG preceding_range_shifted = 0;
      if (SUCCEEDED(selected_range->Clone(&preceding_range)) &&
          SUCCEEDED(preceding_range->Collapse(edit_cookie, TF_ANCHOR_START)) &&
          SUCCEEDED(preceding_range->ShiftStart(
              edit_cookie, -kMaxSurroundingLength, &preceding_range_shifted,
              &halt_cond))) {
        HRESULT result = TipRangeUtil::GetText(
            preceding_range.get(), edit_cookie, &result_.preceding_text);
        result_.has_preceding_text = SUCCEEDED(result);
      }
    }

    {
      wil::com_ptr_nothrow<ITfRange> following_range;
      LONG following_range_shifted = 0;
      if (SUCCEEDED(selected_range->Clone(&following_range)) &&
          SUCCEEDED(following_range->Collapse(edit_cookie, TF_ANCHOR_END)) &&
          SUCCEEDED(following_range->ShiftEnd(
              edit_cookie, kMaxSurroundingLength, &following_range_shifted,
              &halt_cond))) {
        HRESULT result = TipRangeUtil::GetText(
            following_range.get(), edit_cookie, &result_.following_text);
        result_.has_following_text = SUCCEEDED(result);
      }
    }

    return S_OK;
  }

  wil::com_ptr_nothrow<ITfContext> context_;
  TipSurroundingTextInfo result_;
  bool move_anchor_;
  bool include_context_ai_;
  HWND split_editor_;
};

class PrecedingTextDeleter final : public TipComImplements<ITfEditSession> {
 public:
  PrecedingTextDeleter(wil::com_ptr_nothrow<ITfContext> context,
                       size_t num_characters_in_codepoint)
      : context_(std::move(context)),
        num_characters_in_codepoint_(num_characters_in_codepoint) {}

 private:
  STDMETHODIMP DoEditSession(TfEditCookie edit_cookie) override {
    HRESULT result = S_OK;

    wil::com_ptr_nothrow<ITfRange> selected_range;
    result = TipRangeUtil::GetDefaultSelection(context_.get(), edit_cookie,
                                               &selected_range, nullptr);
    if (FAILED(result)) {
      return result;
    }

    const TF_HALTCOND halt_cond = {nullptr, TF_ANCHOR_START, 0};

    wil::com_ptr_nothrow<ITfRange> preceding_range;
    if (FAILED(selected_range->Clone(&preceding_range))) {
      return E_FAIL;
    }
    if (FAILED(preceding_range->Collapse(edit_cookie, TF_ANCHOR_START))) {
      return E_FAIL;
    }

    // If all the characters are surrogate-pair, |num_characters_in_codepoint_|
    // * 2 is required.
    if (num_characters_in_codepoint_ >= kMaxCharacterLength) {
      return E_UNEXPECTED;
    }
    const LONG initial_offset_utf16 =
        -static_cast<LONG>(num_characters_in_codepoint_) * 2;
    LONG preceding_range_shifted = 0;
    if (FAILED(preceding_range->ShiftStart(edit_cookie, initial_offset_utf16,
                                           &preceding_range_shifted,
                                           &halt_cond))) {
      return E_FAIL;
    }
    std::wstring total_string;
    if (FAILED(TipRangeUtil::GetText(preceding_range.get(), edit_cookie,
                                     &total_string))) {
      return E_FAIL;
    }
    if (total_string.empty()) {
      return E_FAIL;
    }

    size_t len_in_utf16 = 0;
    if (!TipSurroundingTextUtil::MeasureCharactersBackward(
            total_string, num_characters_in_codepoint_, &len_in_utf16)) {
      return E_FAIL;
    }

    const LONG final_offset = total_string.size() - len_in_utf16;
    if (FAILED(preceding_range->ShiftStart(
            edit_cookie, final_offset, &preceding_range_shifted, &halt_cond))) {
      return E_FAIL;
    }
    if (final_offset != preceding_range_shifted) {
      return E_FAIL;
    }
    if (FAILED(preceding_range->SetText(edit_cookie, 0, L"", 0))) {
      return E_FAIL;
    }

    return S_OK;
  }

  wil::com_ptr_nothrow<ITfContext> context_;
  size_t num_characters_in_codepoint_;
};

bool GetSurroundingTextImm32(ITfContext* context,
                             ReconvertString::RequestType request_type,
                             TipSurroundingTextInfo* info) {
  wil::com_ptr_nothrow<ITfContextView> context_view;
  if (FAILED(context->GetActiveView(&context_view))) {
    return false;
  }
  if (context_view == nullptr) {
    return false;
  }
  HWND attached_window = nullptr;
  if (FAILED(context_view->GetWnd(&attached_window))) {
    return false;
  }

  UniqueReconvertString reconvert_string =
      ReconvertString::Request(attached_window, request_type);
  if (!reconvert_string) {
    return false;
  }

  std::optional<ReconvertString::Strings> ss = reconvert_string->Decompose();
  if (!ss.has_value()) {
    return false;
  }
  info->in_composition = false;
  info->has_preceding_text = true;
  info->preceding_text.assign(ss->preceding_text.begin(),
                              ss->preceding_text.end());
  info->has_selected_text = true;
  info->selected_text =
      StrCatW(ss->preceding_composition, ss->target, ss->following_composition);
  info->has_following_text = true;
  info->following_text.assign(ss->following_text.begin(),
                              ss->following_text.end());

  return true;
}

}  // namespace

bool TipSurroundingText::Get(TipTextService* text_service, ITfContext* context,
                             TipSurroundingTextInfo* info, bool include_context_ai) {
  if (info == nullptr) {
    return false;
  }
  *info = TipSurroundingTextInfo();

  // Surrounding text retrieval through TSF APIs should be performed only with
  // the full context.
  wil::com_ptr_nothrow<ITfContext> full_context(
      TipTransitoryExtension::AsFullContext(context));
  if (full_context == nullptr) {
    // Legacy IMM32-based editors fall into this category.
    // Try to retrieve surrounding text through IMR_DOCUMENTFEED as a fallback.
    return GetSurroundingTextImm32(
        context, ReconvertString::RequestType::kDocumentFeed, info);
  }

  // When RequestEditSession fails, it does not maintain the reference count.
  // So we need to ensure that AddRef/Release should be called at least once
  // per object.
  const bool split = full_context.get() != context;
  HWND split_editor = nullptr;
  bool protected_key_scope = false;
  auto* manager = text_service->GetThreadManager();
  if (include_context_ai) {
    TraceSplitFixture(split ? "split-context" : "same-context");
    if (split) {
      TraceSplitFixture(IsFocusedKeyContext(manager, context)
                            ? "key-context-focused" : "key-context-not-top");
      const HWND key = ViewWindow(context);
      const HWND editor = ViewWindow(full_context.get());
      TraceSplitFixture(key ? (key == ::GetFocus() ? "key-hwnd-focused" : "key-hwnd-different")
                            : "key-hwnd-absent");
      TraceSplitFixture(editor ? (editor == ::GetFocus() ? "editor-hwnd-focused" : "editor-hwnd-different")
                               : "editor-hwnd-absent");
      // Collect independent fixture checks even when an earlier guard blocks.
      const bool ignored = IsFocusedPlainEditControl(editor);
      (void)ignored;
    }
  }
  if (include_context_ai && split && IsFocusedKeyContext(manager, context)) {
    auto probe = MakeComPtr<KeyCompositionProbe>(context);
    HRESULT probe_result = E_FAIL;
    const HRESULT lock = context->RequestEditSession(text_service->GetClientID(),
                                             probe.get(),
                                             TF_ES_SYNC | TF_ES_READ,
                                             &probe_result);
    TraceSplitFixture(FAILED(lock) || FAILED(probe_result) ? "key-edit-lock-failed" :
                      probe->owned() ? "key-composition-owned" : "key-composition-absent");
    if (SUCCEEDED(lock) &&
        SUCCEEDED(probe_result) && probe->owned()) {
      const auto scope = probe->scope();
      protected_key_scope = scope == ContextAiScopePolicy::kProtected;
      TraceSplitFixture(protected_key_scope ? "key-scope-protected" :
                        scope == ContextAiScopePolicy::kCompositionOnly ? "key-scope-composition-only" : "key-scope-other");
      const HWND hwnd = ViewWindow(full_context.get());
      if (!protected_key_scope &&
          scope != ContextAiScopePolicy::kCompositionOnly &&
          hwnd == ViewWindow(context) && IsFocusedPlainEditControl(hwnd) &&
          IsFocusedKeyContext(manager, context)) {
        TraceSplitFixture("split-editor-accepted");
        split_editor = hwnd;
      }
    }
  }
  info->context_ai_protected = protected_key_scope;
  auto updater = MakeComPtr<SurroudingTextUpdater>(
      full_context, false, include_context_ai && !protected_key_scope,
      split_editor);

  HRESULT edit_session_result = S_OK;
  const HRESULT hr = full_context->RequestEditSession(
      text_service->GetClientID(), updater.get(), TF_ES_SYNC | TF_ES_READ,
      &edit_session_result);
  if (FAILED(hr)) {
    return false;
  }
  if (FAILED(edit_session_result)) {
    return false;
  }

  *info = updater->result();
  info->context_ai_protected |= protected_key_scope;
  if (split_editor &&
      (!IsFocusedPlainEditControl(split_editor) ||
       !IsFocusedKeyContext(manager, context) ||
       TipTransitoryExtension::AsFullContext(context).get() != full_context.get())) {
    TraceSplitFixture("post-read-focus-rejected");
    info->has_context_ai_preceding_text = false;
    info->context_ai_preceding_text.clear();
  }

  return true;
}

bool PrepareForReconversionTSF(TipTextService* text_service,
                               ITfContext* context,
                               TipSurroundingTextInfo* info) {
  // Reconversion through TSF APIs should be performed only with the full
  // context.
  wil::com_ptr_nothrow<ITfContext> full_context(
      TipTransitoryExtension::AsFullContext(context));
  if (full_context == nullptr) {
    return false;
  }

  // When RequestEditSession fails, it does not maintain the reference count.
  // So we need to ensure that AddRef/Release should be called at least once
  // per object.
  auto updater = MakeComPtr<SurroudingTextUpdater>(full_context, true);

  HRESULT edit_session_result = S_OK;
  const HRESULT hr = full_context->RequestEditSession(
      text_service->GetClientID(), updater.get(), TF_ES_SYNC | TF_ES_READWRITE,
      &edit_session_result);
  if (FAILED(hr)) {
    return false;
  }
  if (FAILED(edit_session_result)) {
    return false;
  }

  *info = updater->result();
  return true;
}

bool TipSurroundingText::PrepareForReconversionFromIme(
    TipTextService* text_service, ITfContext* context,
    TipSurroundingTextInfo* info, bool* need_async_reconversion) {
  if (info == nullptr) {
    return false;
  }
  if (need_async_reconversion == nullptr) {
    return false;
  }
  *info = TipSurroundingTextInfo();
  *need_async_reconversion = false;
  if (PrepareForReconversionTSF(text_service, context, info)) {
    return true;
  }
  if (!GetSurroundingTextImm32(
          context, ReconvertString::RequestType::kReconvertString, info)) {
    // Certain apps such as Excel do start reconversions by using
    // ITfFnReconversion protocol upon receiving IMR_RECONVERTSTRING message,
    // even though they return 0 (== failure) to the message.
    // See https://github.com/google/mozc/issues/1384 for details.
    // In this sense, seeing failure here is still a necessary step to support
    // reconversions in such apps. We just need to wait for the app to call into
    // TipReconvertFunction::Reconvert later.
    return false;
  }
  // IMM32-like reconversion requires async edit session.
  *need_async_reconversion = true;
  return true;
}

bool TipSurroundingText::DeletePrecedingText(
    TipTextService* text_service, ITfContext* context,
    size_t num_characters_to_be_deleted_in_codepoint) {
  // Surrounding text deletion through TSF APIs should be performed only with
  // the full context.
  wil::com_ptr_nothrow<ITfContext> full_context(
      TipTransitoryExtension::AsFullContext(context));
  if (full_context == nullptr) {
    return false;
  }

  // When RequestEditSession fails, it does not maintain the reference count.
  // So we need to ensure that AddRef/Release should be called at least once
  // per object.
  auto edit_session = MakeComPtr<PrecedingTextDeleter>(
      full_context, num_characters_to_be_deleted_in_codepoint);

  HRESULT edit_session_result = S_OK;
  const HRESULT hr = full_context->RequestEditSession(
      text_service->GetClientID(), edit_session.get(),
      TF_ES_SYNC | TF_ES_READWRITE, &edit_session_result);
  if (FAILED(hr)) {
    return false;
  }
  if (FAILED(edit_session_result)) {
    return false;
  }
  return true;
}

bool TipSurroundingTextUtil::MeasureCharactersBackward(
    const std::wstring_view text, const size_t characters_in_codepoint,
    size_t* characters_in_utf16) {
  if (characters_in_utf16 == nullptr) {
    return false;
  }
  *characters_in_utf16 = 0;

  // Count characters from the end of |text| with taking surrogate pair into
  // consideration. Finally, we will find that |num_char_in_codepoint|
  // characters consist of |checked_len_in_utf16| UTF16 elements.
  size_t checked_len_in_utf16 = 0;
  size_t num_char_in_codepoint = 0;
  while (true) {
    if (num_char_in_codepoint >= characters_in_codepoint) {
      break;
    }
    if (checked_len_in_utf16 + 1 > text.size()) {
      break;
    }
    ++checked_len_in_utf16;
    const size_t index_low = text.size() - checked_len_in_utf16;
    if (IS_LOW_SURROGATE(text[index_low])) {
      if (checked_len_in_utf16 + 1 <= text.size()) {
        const size_t index_high = text.size() - checked_len_in_utf16 - 1;
        if (IS_HIGH_SURROGATE(text[index_high])) {
          ++checked_len_in_utf16;
        }
      }
    }
    ++num_char_in_codepoint;
  }

  if (num_char_in_codepoint != characters_in_codepoint) {
    return false;
  }
  *characters_in_utf16 = checked_len_in_utf16;
  return true;
}

}  // namespace tsf
}  // namespace win32
}  // namespace mozc
