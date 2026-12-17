// Korean (RUUK01_01) text input: the functions the Korean keyboard library declares that the decomp
// has not written yet. Without them the Korean build does not link.
//
// These are stand-ins, not matches of the original code. They keep the keyboard working the way the
// other versions' keyboard does: the candidate (prediction) box keeps its list in the box itself, as the
// Korean library lays it out, and the Korean-only switches (KS X 1001 filter, Qwerty-only mode, the
// Korean input mode) are accepted and ignored. Typing Hangul goes through code the decomp already has.
#include <game_version.h>

#if VERSION == VERSION_RUUK01_01

#include <lib/textinput/MyTiManager.h>
#include <lib/textinput/tiCandidateBox.h>
#include <lib/textinput/tiCellPhone.h>
#include <lib/textinput/tiInputForm.h>
#include <lib/textinput/tiManager.h>
#include <lib/textinput/tiNw4rManager.h>
#include <lib/textinput/tiPcKeyboard.h>
#include <lib/textinput/tiString.h>

namespace textinput {

// --- Candidate box --------------------------------------------------------------------------------
// The Korean library moved the candidate list out of the caller and into the box (Base::mpCandidates),
// so the caller only forwards to the box.

namespace candidatebox {

void CandidateBoxCaller::resetCandidate() {
    if (mpCandidateBox != NULL) {
        mpCandidateBox->resetCandidate();
    }
    updateCandidate();
}

void CandidateBoxCaller::addCandidate(const wchar16_t *wcString) {
    if (mpCandidateBox != NULL) {
        mpCandidateBox->addCandidate(wcString);
    }
}

void CandidateBoxCaller::updateCandidate() {
    if (mpCandidateBox != NULL) {
        // NULL: the box already holds the list (Base::updateCandidate then only refreshes).
        mpCandidateBox->updateCandidate(NULL);
    }
}

void CandidateBoxCaller::makeEmptyCandidate() {
    if (mpCandidateBox != NULL) {
        mpCandidateBox->resetCandidate();
        mpCandidateBox->makeEmpty(NULL);
    }
}

void Base::resetCandidate() {
    if (mpCandidates != NULL) {
        mpCandidates->mNumCandidate = 0;
    }
}

void Base::addCandidate(const wchar16_t *wcString) {
    if (mpCandidates == NULL || wcString == NULL) {
        return;
    }
    const s32 count = mpCandidates->mNumCandidate;
    if (count < 0 || count >= (s32)ARRAY_LENGTH(mpCandidates->mszCandidate)) {
        return;
    }
    wchar16_t *dst = mpCandidates->mszCandidate[count];
    const u32 cap = ARRAY_LENGTH(mpCandidates->mszCandidate[0]);
    u32 i = 0;
    for (; i + 1 < cap && wcString[i] != 0; i++) {
        dst[i] = wcString[i];
    }
    dst[i] = 0;
    mpCandidates->mNumCandidate = count + 1;
}

void LayoutByNW4R::changeSelectEmpty() {
    changeSelectEmpty_compatible();
}

} // namespace candidatebox

// --- Keyboards ------------------------------------------------------------------------------------

namespace keyboard {

namespace pctype {
void Base::onlyQwerty(bool) {}
void Base::setInputModeCK(u32) {}
} // namespace pctype

namespace cellphonetype {
void Base::setLangKeyActive(bool active) {
    mbLangKeyActive = active;
}
} // namespace cellphonetype

} // namespace keyboard

// --- Layout, input form, strings ------------------------------------------------------------------

namespace nw4rmanager {
const nw4r::lyt::Pane *Layout::getPane(const char *paneName) const {
    return const_cast<Layout *>(this)->getPane(paneName);
}
} // namespace nw4rmanager

namespace inputform {
void Base::updateCandidateState_() {}
} // namespace inputform

namespace tistring {
bool Decolated::clearKana() {
    if (meTranslateMode == TM_Hangul) {
        return muHangulLength == 0;
    }
    return KPRLookAhead(&mKanaQueue, NULL, 0) == 0;
}

void Decolated::EnableKSXFilter(bool) {}
} // namespace tistring

// --- Manager --------------------------------------------------------------------------------------

// The game registers its font with the layouts' resource accessor itself (dKbd), so there is nothing
// more to do here; registering the same link twice would corrupt the accessor's font list.
void Manager::SetFont(nw4r::lyt::FontRefLink *) {}

// Nothing in the library reads the edit buffer yet.
inputform::EditBuffer *Manager::createEditBuffer() {
    return NULL;
}

void Manager::enableKSXFilter(bool) {}

namespace extend {
namespace memo {

void Manager::SetFont(nw4r::lyt::FontRefLink *fontLink) {
    textinput::Manager::SetFont(fontLink);
}

// Like configNormalBigTextWithoutLineFeed, with prediction left on (as configPredictWithoutLineFeed).
void Manager::configPredictBigText() {
    configDefault();
    mpInputForm = mpBigTextInputForm;
    textinput::Manager::init();
    meConfigType = CT_PredictBigText;
    mpCellPhoneKeyboard->setLineFeedButton(false);
    mpPCKeyboard->setLineFeedButton(false);
    mpInputForm->doWordWrap(false);
}

} // namespace memo
} // namespace extend

} // namespace textinput

#endif
