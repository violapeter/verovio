/////////////////////////////////////////////////////////////////////////////
// Name:        justifyfunctor.cpp
// Author:      David Bauer
// Created:     2023
// Copyright (c) Authors and others. All rights reserved.
/////////////////////////////////////////////////////////////////////////////

#include "justifyfunctor.h"

//----------------------------------------------------------------------------

#include "doc.h"
#include "elementpart.h"
#include "measure.h"
#include "section.h"
#include "staff.h"
#include "stem.h"
#include "system.h"
#include "vrv.h"

//----------------------------------------------------------------------------

namespace vrv {

//----------------------------------------------------------------------------
// JustifyXFunctor
//----------------------------------------------------------------------------

JustifyXFunctor::JustifyXFunctor(Doc *doc) : DocFunctor(doc)
{
    m_measureXRel = 0;
    m_justifiableRatio = 1.0;
    m_leftBarLineX = 0;
    m_rightBarLineX = 0;
    m_systemFullWidth = 0;
    m_applySectionRestartShift = false;
    m_currentKnots = NULL;
    m_rightBarLineNewX = 0;
}

FunctorCode JustifyXFunctor::VisitAlignment(Alignment *alignment)
{
    const AlignmentType alignmentType = alignment->GetType();
    if (m_currentKnots) {
        if (alignmentType <= ALIGNMENT_MEASURE_LEFT_BARLINE) {
            // Nothing to do for all left scoreDef elements and the left barline
        }
        else if (alignmentType < ALIGNMENT_MEASURE_RIGHT_BARLINE) {
            // Each alignment where the springs put it, a timestamp one in proportion between its neighbours
            const int x = alignment->GetXRel();
            const std::vector<std::pair<int, int>> &knots = *m_currentKnots;
            int newX = knots.back().second + (x - knots.back().first);
            for (size_t i = 1; i < knots.size(); ++i) {
                if (x > knots.at(i).first) continue;
                const auto &[x0, n0] = knots.at(i - 1);
                const auto &[x1, n1] = knots.at(i);
                newX = (x1 == x0) ? n1 : n0 + (double)(x - x0) * (n1 - n0) / (x1 - x0);
                break;
            }
            alignment->SetXRel(newX);
        }
        else {
            alignment->SetXRel(m_rightBarLineNewX + alignment->GetXRel() - m_rightBarLineX);
        }
        if (alignmentType == ALIGNMENT_MEASURE_END) {
            m_measureXRel += alignment->GetXRel();
        }
        return FUNCTOR_CONTINUE;
    }

    if (alignmentType <= ALIGNMENT_MEASURE_LEFT_BARLINE) {
        // Nothing to do for all left scoreDef elements and the left barline
    }
    else if (alignmentType < ALIGNMENT_MEASURE_RIGHT_BARLINE) {
        // All elements up to the next barline, move them but also take into account the leftBarlineX
        alignment->SetXRel(ceil(((alignment->GetXRel() - m_leftBarLineX) * m_justifiableRatio) + m_leftBarLineX));
    }
    else {
        // Now move the right barline and all right scoreDef elements
        int shift = alignment->GetXRel() - m_rightBarLineX;
        alignment->SetXRel(ceil(((m_rightBarLineX - m_leftBarLineX) * m_justifiableRatio) + m_leftBarLineX + shift));
    }

    // Finally, when reaching the end of the measure, update the measureXRel for the next measure
    if (alignmentType == ALIGNMENT_MEASURE_END) {
        m_measureXRel += alignment->GetXRel();
    }

    return FUNCTOR_CONTINUE;
}

FunctorCode JustifyXFunctor::VisitMeasure(Measure *measure)
{
    if (m_applySectionRestartShift) {
        m_measureXRel += measure->GetSectionRestartShift(m_doc);
        m_applySectionRestartShift = false;
    }

    if (m_measureXRel > 0) {
        measure->SetDrawingXRel(m_measureXRel);
    }
    else {
        m_measureXRel = measure->GetDrawingXRel();
    }

    m_currentKnots = NULL;
    auto knots = m_springKnots.find(measure);
    if (knots != m_springKnots.end() && knots->second.size() >= 2) m_currentKnots = &knots->second;

    measure->m_measureAligner.Process(*this);

    return FUNCTOR_SIBLINGS;
}

FunctorCode JustifyXFunctor::VisitMeasureAligner(MeasureAligner *measureAligner)
{
    m_leftBarLineX = measureAligner->GetLeftBarLineAlignment()->GetXRel();
    m_rightBarLineX = measureAligner->GetRightBarLineAlignment()->GetXRel();
    if (m_currentKnots) m_rightBarLineNewX = m_currentKnots->back().second;

    return FUNCTOR_CONTINUE;
}

FunctorCode JustifyXFunctor::VisitScoreDef(ScoreDef *scoreDef)
{
    if (scoreDef->GetDrawingLabelsWidth() > 0) {
        m_measureXRel += scoreDef->GetDrawingLabelsWidth();
        m_applySectionRestartShift = false;
    }

    return FUNCTOR_SIBLINGS;
}

FunctorCode JustifyXFunctor::VisitSection(Section *section)
{
    if (section->GetRestart() == BOOLEAN_true) {
        m_applySectionRestartShift = true;
    }

    return FUNCTOR_CONTINUE;
}

FunctorCode JustifyXFunctor::VisitSystem(System *system)
{
    m_measureXRel = 0;
    int margins = system->m_systemLeftMar + system->m_systemRightMar;
    int nonJustifiableWidth = margins
        + (system->m_drawingTotalWidth - system->m_drawingJustifiableWidth); // m_drawingTotalWidth includes the labels
    m_justifiableRatio
        = (double)(m_systemFullWidth - nonJustifiableWidth) / ((double)system->m_drawingJustifiableWidth);

    if (m_justifiableRatio < 0.8) {
        // Arbitrary value for avoiding over-compressed justification
        LogWarning("Justification is highly compressed (ratio smaller than 0.8: %lf)", m_justifiableRatio);
        LogWarning("\tSystem full width: %d", m_systemFullWidth);
        LogWarning("\tNon-justifiable width: %d", nonJustifiableWidth);
        LogWarning("\tDrawing justifiable width: %d", system->m_drawingJustifiableWidth);
    }

    // Check if we are on the last system of an mdiv.
    // Do not justify it if the non-justified width is less than a specified percent.
    if (system->IsLastOfMdiv() || system->IsLastOfSelection()) {
        double minLastJust = m_doc->GetOptions()->m_minLastJustification.GetValue();
        if ((minLastJust > 0.0) && (m_justifiableRatio > (1.0 / minLastJust))) {
            return FUNCTOR_SIBLINGS;
        }
    }

    m_springKnots.clear();
    if (m_doc->GetOptions()->m_spacingSprings.GetValue() && m_justifiableRatio > 1.0) {
        this->JustifySprings(system);
    }

    return FUNCTOR_CONTINUE;
}

bool JustifyXFunctor::JustifySprings(System *system)
{
    // Like LilyPond's Simple_spacer: one force stretches every spring of the line by its strength (the space beyond
    // a note head), and a spring held wider already (lyrics, accidentals) stays as it is until the force reaches it
    struct Spring {
        const Alignment *alignment;
        int actual;
        int space;
        int flex;
    };
    std::vector<std::pair<const Measure *, std::vector<Spring>>> measures;
    double flexSum = 0.0;
    double growth = 0.0;
    ListOfObjects objects = system->FindAllDescendantsByType(MEASURE, false);
    for (Object *object : objects) {
        const Measure *measure = vrv_cast<const Measure *>(object);
        const Alignment *left = measure->m_measureAligner.GetLeftBarLineAlignment();
        const Alignment *right = measure->m_measureAligner.GetRightBarLineAlignment();
        if (!left || !right) return false;
        std::vector<const Alignment *> alignments;
        for (const Object *child : measure->m_measureAligner.GetChildren()) {
            const Alignment *alignment = vrv_cast<const Alignment *>(child);
            const AlignmentType type = alignment->GetType();
            if (type <= ALIGNMENT_MEASURE_LEFT_BARLINE || type > ALIGNMENT_MEASURE_RIGHT_BARLINE) continue;
            alignments.push_back(alignment);
        }
        std::stable_sort(alignments.begin(), alignments.end(),
            [](const Alignment *a, const Alignment *b) { return a->GetXRel() < b->GetXRel(); });
        std::vector<Spring> springs;
        int previousX = left->GetXRel();
        for (const Alignment *alignment : alignments) {
            const int actual = alignment->GetXRel() - previousX;
            springs.push_back({ alignment, actual, alignment->GetSpringSpace(), alignment->GetSpringFlex() });
            flexSum += alignment->GetSpringFlex();
            previousX = alignment->GetXRel();
        }
        growth += (m_justifiableRatio - 1.0) * (right->GetXRel() - left->GetXRel());
        measures.push_back({ measure, springs });
    }
    if (flexSum <= 0.0 || growth <= 0.0) return false;

    // The width of all springs at a force: each the wider of what it has and its ideal stretched by the force
    const double held = m_doc->GetOptions()->m_spacingHeldStretch.GetValue();
    auto extra = [&measures, held](double force) {
        double sum = 0.0;
        for (const auto &[measure, springs] : measures) {
            for (const Spring &spring : springs) {
                if (spring.flex <= 0) continue;
                sum += std::max(held * force * spring.flex, spring.space + force * spring.flex - spring.actual);
            }
        }
        return sum;
    };
    double low = 0.0;
    double high = 1.0;
    while (extra(high) < growth && high < 1e6) high *= 2.0;
    for (int i = 0; i < 60; ++i) {
        const double mid = (low + high) / 2.0;
        if (extra(mid) < growth) {
            low = mid;
        }
        else {
            high = mid;
        }
    }
    const double force = high;

    for (const auto &[measure, springs] : measures) {
        const Alignment *left = measure->m_measureAligner.GetLeftBarLineAlignment();
        std::vector<std::pair<int, int>> knots;
        double oldX = left->GetXRel();
        double newX = left->GetXRel();
        knots.push_back({ oldX, newX });
        for (const Spring &spring : springs) {
            oldX += spring.actual;
            double length = spring.actual;
            if (spring.flex > 0) {
                length = std::max<double>(
                    spring.actual + held * force * spring.flex, spring.space + force * spring.flex);
            }
            newX += length;
            knots.push_back({ oldX, ceil(newX) });
        }
        m_springKnots[measure] = knots;
    }
    return true;
}

//----------------------------------------------------------------------------
// JustifyYFunctor
//----------------------------------------------------------------------------

JustifyYFunctor::JustifyYFunctor(Doc *doc) : DocFunctor(doc)
{
    m_cumulatedShift = 0;
    m_relativeShift = 0;
    m_spaceToDistribute = 0;
    m_justificationSum = 0.0;
}

FunctorCode JustifyYFunctor::VisitStaffAlignment(StaffAlignment *staffAlignment)
{
    if (m_justificationSum <= 0.0) return FUNCTOR_STOP;
    if (m_spaceToDistribute <= 0) return FUNCTOR_STOP;

    // Skip bottom aligner and first staff
    if (staffAlignment->GetStaff() && (staffAlignment->GetSpacingType() != SystemAligner::SpacingType::System)) {
        const int shift = staffAlignment->GetJustificationFactor(m_doc) / m_justificationSum * m_spaceToDistribute;
        m_relativeShift += shift;
        m_cumulatedShift += shift;

        staffAlignment->SetYRel(staffAlignment->GetYRel() - m_relativeShift);
    }

    m_shiftForStaff[staffAlignment] = m_cumulatedShift;

    return FUNCTOR_SIBLINGS;
}

FunctorCode JustifyYFunctor::VisitSystem(System *system)
{
    if (m_justificationSum <= 0.0) return FUNCTOR_STOP;
    if (m_spaceToDistribute <= 0) return FUNCTOR_STOP;

    const double systemJustificationFactor = m_doc->GetOptions()->m_justificationSystem.GetValue();
    const double shift = systemJustificationFactor / m_justificationSum * m_spaceToDistribute;

    if (!system->IsFirstInPage()) {
        m_cumulatedShift += shift;
    }

    system->SetDrawingYRel(system->GetDrawingY() - m_cumulatedShift);

    m_relativeShift = 0;
    system->m_systemAligner.Process(*this);

    return FUNCTOR_SIBLINGS;
}

//----------------------------------------------------------------------------
// JustifyYAdjustCrossStaffFunctor
//----------------------------------------------------------------------------

JustifyYAdjustCrossStaffFunctor::JustifyYAdjustCrossStaffFunctor(Doc *doc) : DocFunctor(doc) {}

FunctorCode JustifyYAdjustCrossStaffFunctor::VisitChord(Chord *chord)
{
    // Check if chord spreads across several staves
    std::map<int, Staff *> extremalStaves;
    for (Note *note : { chord->GetTopNote(), chord->GetBottomNote() }) {
        Staff *staff = note->GetAncestorStaff(RESOLVE_CROSS_STAFF);
        extremalStaves.insert({ staff->GetN(), staff });
    }
    // get chord parent staff
    Staff *staff = chord->GetAncestorStaff(RESOLVE_CROSS_STAFF);
    extremalStaves.insert({ staff->GetN(), staff });

    if (extremalStaves.size() < 2) return FUNCTOR_CONTINUE;

    const int shift = this->GetShift(extremalStaves.rbegin()->second) - this->GetShift(extremalStaves.begin()->second);

    // Add the shift to the stem length of the chord
    Stem *stem = vrv_cast<Stem *>(chord->FindDescendantByType(STEM));
    if (!stem) return FUNCTOR_CONTINUE;

    const int stemLen = stem->GetDrawingStemLen();
    if (stem->GetDrawingStemDir() == STEMDIRECTION_up) {
        stem->SetDrawingStemLen(stemLen - shift);
    }
    else {
        stem->SetDrawingStemLen(stemLen + shift);
    }

    // Reposition the stem
    Staff *rootStaff = (stem->GetDrawingStemDir() == STEMDIRECTION_up) ? extremalStaves.rbegin()->second
                                                                       : extremalStaves.begin()->second;
    stem->SetDrawingYRel(stem->GetDrawingYRel() + this->GetShift(staff) - this->GetShift(rootStaff));

    // Add the shift to the flag position
    Flag *flag = vrv_cast<Flag *>(stem->FindDescendantByType(FLAG));
    if (flag) {
        const int sign = (stem->GetDrawingStemDir() == STEMDIRECTION_up) ? 1 : -1;
        flag->SetDrawingYRel(flag->GetDrawingYRel() + sign * shift);
    }

    return FUNCTOR_CONTINUE;
}

int JustifyYAdjustCrossStaffFunctor::GetShift(const Staff *staff) const
{
    const StaffAlignment *alignment = staff->GetAlignment();
    if (m_shiftForStaff.find(alignment) != m_shiftForStaff.end()) {
        return m_shiftForStaff.at(alignment);
    }
    return 0;
}

} // namespace vrv
