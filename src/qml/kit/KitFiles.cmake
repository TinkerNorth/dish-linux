# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
#
# The canonical list of design-kit QML files for the app's `Dish`
# qt_add_qml_module (URI Dish.Chrome).
#
# Paths are relative to the REPO ROOT because the app module is declared there
# and Qt derives each file's resource alias from the path relative to the
# declaring CMakeLists' directory.

set(DISH_KIT_FACE_QML_FILES
    src/qml/kit/face/ButtonFace.qml
    src/qml/kit/face/ControlFace.qml
    src/qml/kit/face/FocusFace.qml)

set(DISH_KIT_QML_FILES
    src/qml/kit/SectionHeader.qml
    src/qml/kit/BindingDirection.qml
    src/qml/kit/SessionDisclosure.qml
    src/qml/kit/KitButton.qml
    src/qml/kit/OutlineButton.qml
    # The installer's text-only action; kit member because a link row is a
    # design idiom, not an installer detail.
    src/qml/kit/Card.qml
    src/qml/kit/StatusDot.qml
    src/qml/kit/StatusMark.qml
    src/qml/kit/BrandGlyph.qml
    # The app identity mark (dish-logo) with the busy pulse.
    src/qml/kit/AppMark.qml
    src/qml/kit/LabeledSwitch.qml
    src/qml/kit/KitTextField.qml
    # KitTextField's multi-line sibling, for the support report's own words.
    src/qml/kit/KitTextArea.qml
    src/qml/kit/Page.qml
    src/qml/kit/ContentDialog.qml
    src/qml/kit/Eyebrow.qml
    src/qml/kit/SegmentedControl.qml
    src/qml/kit/ComboButton.qml
    src/qml/kit/SliderRow.qml
    src/qml/kit/RadioMark.qml
    src/qml/kit/RowButton.qml
    src/qml/kit/CapabilityChip.qml
    src/qml/kit/LiveStat.qml
    src/qml/kit/DishProgressBar.qml
    # The one button type; KitButton/OutlineButton are aliases over it.
    src/qml/kit/DishButton.qml
    # The one themed tooltip. A bare ToolTip resolves Basic's system-palette
    # delegate, which reads as an unthemed white slab in both appearances.
    src/qml/kit/DishToolTip.qml
    src/qml/kit/Callout.qml
    src/qml/kit/SelectRow.qml
    src/qml/kit/OptionCard.qml
    src/qml/kit/ActionCard.qml
    src/qml/kit/ActivatableCard.qml
    src/qml/kit/CardGrid.qml
    src/qml/kit/DarkCinemaButton.qml
    src/qml/kit/DashedFrame.qml
    src/qml/kit/DishContextMenu.qml
    src/qml/kit/PlaySideDrawer.qml
    src/qml/kit/SlotMeter.qml
    src/qml/kit/BindingCard.qml
    src/qml/kit/ControllerCard.qml
    src/qml/kit/PcCard.qml
    src/qml/kit/AppTile.qml
    src/qml/kit/PlayCard.qml
    src/qml/kit/DirectOfferCard.qml
    # The shared loading/error/empty states every page binds. See
    # ARCHITECTURE.md §7 "bind all the states".
    src/qml/kit/LoadingSpinner.qml
    src/qml/kit/ErrorBanner.qml
    src/qml/kit/EmptyState.qml
    src/qml/kit/NotificationToastHost.qml
    src/qml/kit/WireLine.qml
    # WireLine's vertical sibling and the hero rail's dashed ellipse. Kit
    # members rather than installer-local files because the wire vocabulary is
    # one system and the app may draw them next.
    src/qml/kit/StepList.qml
    src/qml/kit/BindingStrip.qml
    src/qml/kit/CapabilityTable.qml
    # One stick on its gate, for the controller inspector.
    src/qml/kit/StickPlot.qml
    src/qml/kit/WizardBanner.qml
    src/qml/kit/ConfirmDialog.qml
    src/qml/kit/ApplyOverlay.qml
    src/qml/kit/BlockerDialog.qml
    # The visual-regression gallery. Deliberately has no runtime entry
    # point: it is reached only by editing Main.qml.
    src/qml/kit/KitGallery.qml)
