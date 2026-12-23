#pragma once

// The arrange commands' choices as QML names them: ``CanvasOrder.Front``,
// ``CanvasAlign.Left``, ``CanvasDistribute.Horizontal``,
// ``CanvasFlip.Vertical``. SlideObjectsSession's reorderSelected, align,
// distribute and flip take one, so a misspelt choice is a qmllint error
// rather than a refusal at run time. Each choice has core's value. Each enum is
// an int underneath, so any number QML passes is a value of it and core_of can
// refuse the rest.

#include <seventhslide/canvas/layout.hpp>
#include <seventhslide/freeform/doc_edit.hpp>

#include <QObject>
#include <QtQml/qqmlregistration.h>

#include <optional>

namespace seventhslide::app {

namespace CanvasOrderQml {
Q_NAMESPACE
QML_NAMED_ELEMENT(CanvasOrder)

enum Order : int {
    Front = int(freeform::ZOrderOp::ToFront),
    Forward = int(freeform::ZOrderOp::Forward),
    Backward = int(freeform::ZOrderOp::Backward),
    Back = int(freeform::ZOrderOp::ToBack),
};
Q_ENUM_NS(Order)

} // namespace CanvasOrderQml

namespace CanvasAlignQml {
Q_NAMESPACE
QML_NAMED_ELEMENT(CanvasAlign)

enum Align : int {
    Left = int(canvas::Align::Left),
    Center = int(canvas::Align::Center),
    Right = int(canvas::Align::Right),
    Top = int(canvas::Align::Top),
    Middle = int(canvas::Align::Middle),
    Bottom = int(canvas::Align::Bottom),
};
Q_ENUM_NS(Align)

} // namespace CanvasAlignQml

namespace CanvasDistributeQml {
Q_NAMESPACE
QML_NAMED_ELEMENT(CanvasDistribute)

enum Distribute : int {
    Horizontal = int(canvas::Distribute::Horizontal),
    Vertical = int(canvas::Distribute::Vertical),
};
Q_ENUM_NS(Distribute)

} // namespace CanvasDistributeQml

namespace CanvasFlipQml {
Q_NAMESPACE
QML_NAMED_ELEMENT(CanvasFlip)

enum Axis : int {
    Horizontal = int(canvas::FlipAxis::Horizontal),
    Vertical = int(canvas::FlipAxis::Vertical),
};
Q_ENUM_NS(Axis)

} // namespace CanvasFlipQml

/// ``choice``, a value of one of these enums, as core's; nullopt for a number
/// outside it. ``last`` is core's last value.
template <class Core>
[[nodiscard]] constexpr std::optional<Core> core_of(int choice, Core last) noexcept
{
    return choice >= 0 && choice <= static_cast<int>(last)
               ? std::optional(static_cast<Core>(choice))
               : std::nullopt;
}

} // namespace seventhslide::app
