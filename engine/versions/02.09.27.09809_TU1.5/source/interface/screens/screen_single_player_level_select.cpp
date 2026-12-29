/* ---------- headers */

#include "cseries/cseries.h"
#include "bitmaps/bitmap_group.h"
#include "cseries/cseries_errors.h"
#include "interface/screens/screen_error_dialog.h"
#include "interface/screens/screen_single_player_difficulty_select.h"
#include "interface/screens/screen_single_player_level_select.h"
#include "interface/user_interface_automation.h"
#include "interface/user_interface_bitmap_block.h"
#include "interface/user_interface_channel.h"
#include "interface/user_interface_controller.h"
#include "interface/user_interface_networking.h"
#include "interface/user_interface_utilities.h"
#include "main/console.h"
#include "main/level_definitions.h"
#include "main/levels.h"
#include "main/loading.h"
#include "math/integer_math.h"
#include "memory/data.h"
#include "saved_games/game_state.h"
#ifdef OPENH2_NATIVE
#include "port/mcc_content.h"
#include "port/port_runtime.h"
#endif

/* ---------- constants */

#define THIS_FILE "\\halo2\\main\\source\\interface\\screens\\screen_single_player_level_select.cpp"

/* ---------- globals */

bool g_force_campaign_maps_unlocked = false;

/* ---------- public code */

c_single_player_level_list::c_single_player_level_list(short controller_mask, bool coop) :
	c_list_widget(controller_mask),
	m_list_items(),
	m_item_selected_slot(this, &c_single_player_level_list::single_player_level_selected),
	m_coop(coop),
	m_has_persistent_storage(false),
#ifdef OPENH2_NATIVE
	m_source_stage(false),
#endif
	m_last_map_id(_map_id_none)
{
	e_campaign_id campaign = _campaign_id_default;
	s_data_array *handles = levels_get_campaign_map_handles(campaign);
	if (campaign != _campaign_id_none)
	{
		user_interface_set_selected_campaign_id(campaign);
	}
	else
	{
		error(_error_silent, "### ERROR c_single_player_level_list: couldn't find any campaigns");
	}

	long alloc_count = handles->count;
#ifdef OPENH2_NATIVE
	if (alloc_count < 2) alloc_count = 2;
#endif
	m_list_data = user_interface_data_new_tracked("campaign level handles", alloc_count, sizeof(s_level_handle_datum), THIS_FILE, 65);
	match_assert(THIS_FILE, 66, m_list_data!=NULL);
	data_make_valid(m_list_data);

#ifdef OPENH2_NATIVE
	populate_level_list();
#else
	e_map_id highest_completed = user_interface_get_highest_completed_solo_level();
	if (get_coop())
	{
		highest_completed = MAX(highest_completed, (e_map_id)(_map_id_first_coop - 1));
	}
	c_data_iterator<s_level_handle_datum> iterator;
	iterator.begin(handles);
	while (iterator.next())
	{
		s_level_handle_datum *datum = iterator.get_datum();
		if (get_coop() && datum->map_id < _map_id_first_coop)
		{
			/* not available in co-op */
		}
		else
		{
			long index = datum_new(m_list_data);
			s_level_handle_datum *list_datum = DATUM_GET(m_list_data, index, s_level_handle_datum);
			s_campaign_ui_level_definition const *level_def = levels_get_ui_campaign_map(_campaign_id_default, datum->map_id);
			list_datum->requires_unlock = datum->requires_unlock;
			list_datum->map_id = datum->map_id;
			m_last_map_id = datum->map_id;
			if (level_def != NULL && level_def->bitmap.index != NONE)
			{
				user_interface_precache_bitmaps_from_tag(level_def->bitmap.index);
			}
			if (!g_force_campaign_maps_unlocked && datum->map_id > highest_completed)
			{
				break;
			}
		}
	}
#endif

	connect(&m_item_selected_signal, &m_item_selected_slot);
}

#ifdef OPENH2_NATIVE
bool c_single_player_level_list::use_native_source_stage() const
{
	return !(port_get_config() && port_get_config()->xbox_authentic);
}

void c_single_player_level_list::populate_source_list()
{
	data_delete_all(m_list_data);
	for (long i = 0; i < 2; i++)
	{
		long idx = datum_new(m_list_data);
		if (idx != NONE)
		{
			s_level_handle_datum *list_datum = DATUM_GET(m_list_data, idx, s_level_handle_datum);
			list_datum->requires_unlock = false;
			list_datum->map_id = (e_map_id)i;
		}
	}
}

void c_single_player_level_list::populate_level_list()
{
	e_campaign_id campaign = _campaign_id_default;
	s_data_array *handles = levels_get_campaign_map_handles(campaign);
	e_map_id highest_completed = user_interface_get_highest_completed_solo_level();
	if (get_coop())
	{
		highest_completed = MAX(highest_completed, (e_map_id)(_map_id_first_coop - 1));
	}
	data_delete_all(m_list_data);
	m_last_map_id = _map_id_none;
	c_data_iterator<s_level_handle_datum> iterator;
	iterator.begin(handles);
	while (iterator.next())
	{
		s_level_handle_datum *datum = iterator.get_datum();
		if (get_coop() && datum->map_id < _map_id_first_coop)
		{
			/* not available in co-op */
		}
		else
		{
			long index = datum_new(m_list_data);
			if (index != NONE)
			{
				s_level_handle_datum *list_datum = DATUM_GET(m_list_data, index, s_level_handle_datum);
				s_campaign_ui_level_definition const *level_def = levels_get_ui_campaign_map(_campaign_id_default, datum->map_id);
				list_datum->requires_unlock = datum->requires_unlock;
				list_datum->map_id = datum->map_id;
				m_last_map_id = datum->map_id;
				if (level_def != NULL && level_def->bitmap.index != NONE)
				{
					user_interface_precache_bitmaps_from_tag(level_def->bitmap.index);
				}
				if (!g_force_campaign_maps_unlocked && datum->map_id > highest_completed)
				{
					break;
				}
			}
		}
	}
}

void c_single_player_level_list::show_source_stage()
{
	m_source_stage = true;
	populate_source_list();
	reset_list_item_indices();
	restore_focused_list_item_by_absolute_index(oh2_map_source_get() == k_oh2_map_source_mcc ? 1 : 0);
	if (get_children() != NULL && get_focused_child() == NULL)
	{
		transfer_focus_to_child(get_children());
	}
}
#endif

void c_single_player_level_list::initialize()
{
#ifdef OPENH2_NATIVE
	if (use_native_source_stage())
	{
		m_source_stage = true;
		populate_source_list();
		c_list_widget::initialize();
		restore_focused_list_item_by_absolute_index(oh2_map_source_get() == k_oh2_map_source_mcc ? 1 : 0);
		return;
	}
	m_source_stage = false;
	populate_level_list();
#endif
	e_map_id last_level = user_interface_get_last_campaign_level();
	c_list_widget::initialize();

	if (last_level <= m_last_map_id)
	{
		c_data_iterator<s_level_handle_datum> iterator;
		iterator.begin(m_list_data);
		while (iterator.next())
		{
			if (last_level == iterator.get_datum()->map_id)
			{
				restore_focused_list_item_by_datum_index(iterator.get_index());
				break;
			}
		}
	}
}

bool c_single_player_level_list::handle_event(s_event_record *event)
{
	bool handled = false;

	if (event->type == _event_type_automation)
	{
		switch (event->event_value)
		{
		case _automation_mode_campaign_single_player:
		{
			long focused_index = get_focused_item_index();
			single_player_level_selected(event, focused_index);
			handled = true;
			break;
		}
		default:
			console_printf("unhandled automation type");
			break;
		}
	}

	if (!handled)
	{
		handled = c_list_widget::handle_event(event);
	}

	return handled;
}

void c_single_player_level_list::format_item(c_list_item_widget *item, e_list_item_skin skin)
{
	match_assert(THIS_FILE, 173, item!=NULL);

	long datum_index = item->get_data_index();
	c_text_widget *text = item->try_and_get_nth_text_widget(0);
	if (datum_index != NONE)
	{
		s_level_handle_datum *datum = DATUM_GET(m_list_data, datum_index, s_level_handle_datum);
#ifdef OPENH2_NATIVE
		if (m_source_stage)
		{
			if (text != NULL)
			{
				text->set_string((long)datum->map_id == 1 ? L"MCC HALO 2 MAPS" : L"HALO 2 MAPS (XBOX)");
			}
			return;
		}
#endif
		s_campaign_ui_level_definition const *level = levels_get_ui_campaign_map(_campaign_id_default, datum->map_id);
		if (level != NULL && text != NULL)
		{
			text->set_string(campaign_ui_level_definition_get_name(level));
		}
	}
	else if (text != NULL)
	{
		text->set_string(L"");
	}
}

void c_single_player_level_list::single_player_level_selected(s_event_record *const &event, long const &datum_index)
{
	if (datum_index != NONE)
	{
#ifdef OPENH2_NATIVE
		if (m_source_stage)
		{
			s_level_handle_datum *sdatum = DATUM_GET(m_list_data, datum_index, s_level_handle_datum);
			if ((long)sdatum->map_id == 1)
			{
				if (!mcc_content_is_active())
				{
					char detected[600] = "";
					if (mcc_content_auto_detect(detected, sizeof(detected)))
					{
						mcc_content_initialize(detected);
					}
				}
				oh2_map_source_set(k_oh2_map_source_mcc);
			}
			else
			{
				oh2_map_source_set(k_oh2_map_source_standard);
			}
			m_source_stage = false;
			populate_level_list();
			reset_list_item_indices();
			for (c_user_interface_widget *c = get_children(); c != NULL; c = c->get_next())
			{
				if (c->has_focus()) c->set_focus(false);
			}
			if (get_children() != NULL)
			{
				transfer_focus_to_child(get_children());
				send_highlighted_signal_for_item(get_children());
			}
			return;
		}
#endif
		long profile_index = user_interface_get_solo_campaign_player_profile_index();
		if (profile_index != NONE)
		{
			if (game_state_make_valid_persistent_storage(profile_index))
			{
				m_has_persistent_storage = true;
			}
			else
			{
				display_error_dialog_ok(
					_user_interface_channel_game_error,
					_ui_error_need_more_space_for_saved_game,
					_console_window,
					FLAG(event->controller),
					NULL,
					NULL);
			}
		}

		if (m_has_persistent_storage || get_coop())
		{
			s_level_handle_datum *datum = DATUM_GET(m_list_data, datum_index, s_level_handle_datum);
			s_campaign_runtime_level_definition const *level_def = levels_get_runtime_campaign_map(_campaign_id_default, datum->map_id);
			char const *map_file = level_def->scenario_file;
			user_interface_set_selected_campaign_map_id(level_def->map_id);
			if (user_interface_squad_is_leader())
			{
				user_interface_game_settings_set_map(_campaign_id_default, level_def->map_id);
			}
			user_interface_set_last_campaign_level(level_def->map_id);
			main_load_map(map_file, _map_load_type_precache);
			if (get_coop())
			{
				get_parent_screen()->transition_out();
			}
			else
			{
				c_screen_widget_setup_parameters setup_parameters;
				setup_parameters.initialize(
					FLAG(event->controller),
					_user_interface_channel_gameshell_screen,
					_console_window,
					c_screen_single_player_difficulty_select::load_for_single_player);
				setup_parameters.load();
			}
		}
	}
	else
	{
		error(_error_silent, "invalid single player level selected");
	}
}

#ifdef OPENH2_NATIVE
bool c_screen_single_player_level_select::handle_event(s_event_record *event)
{
	if (event != NULL &&
		event->type == _event_type_button_press &&
		(event->component == _controller_component_button_b || event->component == _controller_component_button_back) &&
		m_list.use_native_source_stage() &&
		!m_list.is_source_stage())
	{
		m_list.show_source_stage();
		return true;
	}
	return c_screen_widget::handle_event(event);
}
#endif

void c_screen_single_player_level_select::update()
{
#ifdef OPENH2_NATIVE
	if (m_list.is_source_stage())
	{
		m_header_text.set_string(L"SELECT CAMPAIGN SOURCE");
		c_text_widget *level_description = try_and_get_nth_text_widget(2);
		c_bitmap_widget *level_bitmap = try_and_get_nth_bitmap_widget(0);
		s_level_handle_datum *src_datum = static_cast<s_level_handle_datum *>(datum_try_and_get(m_list.get_list_data(), m_list.get_focused_item_index()));
		bool is_mcc = (src_datum != NULL && (long)src_datum->map_id == 1);
		if (level_description != NULL)
		{
			if (is_mcc)
			{
				level_description->set_string(mcc_content_is_active()
					? L"Halo: MCC Halo 2 campaign maps — DETECTED."
					: L"MCC Halo 2 maps not detected. Click LINK MCC DIR in FaberOnline.");
			}
			else
			{
				level_description->set_string(L"Original 2004 Xbox Halo 2 campaign levels.");
			}
		}
		if (level_bitmap != NULL)
		{
			s_data_array *handles = levels_get_campaign_map_handles(_campaign_id_default);
			long first = handles ? data_next_index(handles, NONE) : NONE;
			if (first != NONE)
			{
				s_level_handle_datum *first_d = DATUM_GET(handles, first, s_level_handle_datum);
				s_campaign_ui_level_definition const *first_def = levels_get_ui_campaign_map(_campaign_id_default, first_d->map_id);
				if (first_def != NULL)
				{
					level_bitmap->set_bitmap(bitmap_group_try_and_get_bitmap(first_def->bitmap.index, 0));
				}
			}
		}
		c_user_interface_widget::update();
		return;
	}
	else if (m_list.use_native_source_stage())
	{
		m_header_text.set_string(L"SELECT LEVEL");
	}
#endif
	long focused_index = m_list.get_focused_item_index();
	s_level_handle_datum *datum = static_cast<s_level_handle_datum *>(datum_try_and_get(m_list.get_list_data(), focused_index));
	if (datum != NULL)
	{
		s_campaign_ui_level_definition const *level_definition = levels_get_ui_campaign_map(_campaign_id_default, datum->map_id);
		if (level_definition != NULL)
		{
			c_bitmap_widget *level_bitmap = try_and_get_nth_bitmap_widget(0);
			c_text_widget *level_description = try_and_get_nth_text_widget(2);
			if (level_bitmap != NULL)
			{
				bitmap_data *bitmap = bitmap_group_try_and_get_bitmap(level_definition->bitmap.index, 0);
				level_bitmap->set_bitmap(bitmap);
			}
			level_description->set_string(campaign_ui_level_definition_get_description(level_definition));
		}
	}

	c_user_interface_widget::update();
}
