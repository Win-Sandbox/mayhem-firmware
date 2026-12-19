#include "ui_notifications.hpp"

#include "i2cdevmanager.hpp"
#include "ui_navigation.hpp"

extern ui::SystemView* system_view_ptr;

namespace ui {

// Defined in ui_navigation.cpp (shared with ModalMessageView): Nextorix
// double-line panel on r, surface fill of its inside except the holes.
void paint_nx_panel(Painter& painter, Rect r, Color frame, const Rect* holes, size_t n);

namespace {

// Outer frame, 1px gap, inner frame: content starts 3px inside the entry.
constexpr int frame_inset = 3;

}  // namespace

NotificationEntryView::NotificationEntryView(NotificationEntry entry, NotificationView* notifhandler)
    : entry_(std::move(entry)), notifhandler_(notifhandler) {
    // The frame is drawn by paint(); background/border stay unused members.
    add_children({&title_text, &message_text, &close_button});
    title_text.set_parent_rect({frame_inset, frame_inset, UI_POS_WIDTH_REMAINING(4) - 2 * frame_inset, UI_POS_HEIGHT(1)});
    close_button.set_parent_rect({UI_POS_X_RIGHT(4) - frame_inset, frame_inset, UI_POS_WIDTH(4), UI_POS_HEIGHT(2)});
    if (entry_.icon != NOTIF_ICON_NONE) {
        add_child(&icon_image);
        icon_image.set_parent_rect({frame_inset, UI_POS_Y(1) + frame_inset, UI_POS_WIDTH(2), UI_POS_HEIGHT(1)});
        icon_image.set_foreground(Theme::chrome().text);
        icon_image.set_background(Theme::chrome().surface);
        message_text.set_parent_rect({UI_POS_X(2) + 5, UI_POS_Y(1) + frame_inset, UI_POS_WIDTH_REMAINING(7), UI_POS_HEIGHT(2)});
        if (entry_.icon == NOTIF_ICON_MESSAGE) {
            icon_image.set_bitmap(&bitmap_icon_pocsag);
        }

    } else {
        message_text.set_parent_rect({UI_POS_X(1), UI_POS_Y(1) + frame_inset, UI_POS_WIDTH_REMAINING(5) - frame_inset, UI_POS_HEIGHT(2)});
    }
    title_text.set_style(Theme::surface_style(SurfaceText::Accent));
    title_text.set(entry_.title);
    message_text.set_style(Theme::surface_style(SurfaceText::Text));
    message_text.set(entry_.message);

    close_button.on_select = [this](Button&) {
        if (notifhandler_) {
            notifhandler_->remove_notification(entry_.id);
        }
    };

    message_text.on_select = [this](Text&) {
        if (!entry_.source_app.empty() && notifhandler_) {
            notifhandler_->open_notification(entry_.source_app);
            // notifhandler_->remove_notification(entry_.id);
        }
    };
    title_text.on_select = message_text.on_select;
}

void NotificationEntryView::paint(Painter& painter) {
    const auto& chrome = Theme::chrome();
    // Children are repainted right after this; take their colours from the
    // current theme.
    title_text.set_style(Theme::surface_style(SurfaceText::Accent));
    message_text.set_style(Theme::surface_style(SurfaceText::Text));
    icon_image.set_foreground(chrome.text);
    icon_image.set_background(chrome.surface);

    // The children paint all of their rects (the icon only when it has a
    // bitmap), so the panel fill skips them: each pixel is written once.
    const Rect holes[]{title_text.screen_rect(), message_text.screen_rect(), close_button.screen_rect(), icon_image.screen_rect()};
    paint_nx_panel(painter, screen_rect(), chrome.accent, holes, (entry_.icon == NOTIF_ICON_MESSAGE) ? 4 : 3);
}

NotificationView::NotificationView(NavigationView& nav)
    : nav_(nav) {
    signal_token_tick_second = rtc_time::signal_tick_second += [this]() {
        this->on_tick_second();
    };
}

NotificationView::~NotificationView() {
    rtc_time::signal_tick_second -= signal_token_tick_second;
}

void NotificationView::on_tick_second() {
    bool changed = false;
    for (size_t i = 0; i < notification_views_.size();) {
        if (notification_views_[i]->entry()->increase_time(1000)) {
            erase_notification(i);
            changed = true;
        } else {
            i++;
        }
    }

    if (changed) {
        rearrange_notifications();
    }
}

void NotificationView::erase_notification(size_t index) {
    auto* entry = notification_views_[index].get();
    auto* dispatcher = i2cdev::I2CDevManager::get_event_dispatcher();
    for (auto* child : entry->children()) {
        if (dispatcher && dispatcher->captured_widget == child)
            dispatcher->captured_widget = nullptr;
        if (child->has_focus()) {
            child->blur();
            nav_.focus();
        }
    }

    // remove_child calls set_parent on the entry, so it must still be alive.
    remove_child(entry);
    notification_views_.erase(notification_views_.begin() + index);
}

void NotificationView::rearrange_notifications() {
    while (children().size() > 0) {
        remove_child(children().back());
    }

    const int entry_height = UI_POS_HEIGHT(3) + 2 * frame_inset;
    int index = 0;

    for (auto& view_ptr : notification_views_) {
        view_ptr->set_parent_rect({UI_POS_X(0),
                                   (Coord)(UI_POS_Y(0) + (index * entry_height)),
                                   UI_POS_MAXWIDTH,
                                   entry_height});
        add_child(view_ptr.get());
        index++;
    }

    // Same count: the rect is unchanged and the re-added entries, already dirty,
    // repaint all of it, so this view's own background fill is skipped.
    if (parent_rect().height() != index * entry_height) {
        set_parent_rect({UI_POS_X(0), UI_POS_Y(0), UI_POS_MAXWIDTH, (Coord)(notification_views_.size() * entry_height)});
        // refresh screen!!!
        system_view_ptr->set_dirty();
    }
}

void NotificationView::add_notification(NotificationEntry entry) {
    if (notification_views_.size() >= max_notifications) {
        erase_notification(0);
    }
    entry.id = ++curr_not_id;
    notification_views_.push_back(std::make_unique<NotificationEntryView>(std::move(entry), this));

    rearrange_notifications();
}

void NotificationView::remove_notification(uint16_t id) {
    bool found = false;
    size_t found_index = 0;

    for (size_t i = 0; i < notification_views_.size(); i++) {
        if (notification_views_[i]->id() == id) {
            found = true;
            found_index = i;
            break;
        }
    }

    if (found) {
        erase_notification(found_index);
        rearrange_notifications();
    }
}

void NotificationView::open_notification(std::string app_name) {
    if (app_name.empty()) return;
    nav_.StartAppByName(app_name.c_str());
}

}  // namespace ui