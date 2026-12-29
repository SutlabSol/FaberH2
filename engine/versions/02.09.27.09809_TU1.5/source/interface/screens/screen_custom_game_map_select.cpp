/* ---------- headers */

#include "cseries/cseries.h"
#include "bitmaps/bitmap_group.h"
#include "cseries/cseries_errors.h"
#include "interface/screens/screen_custom_game_map_select.h"
#include "interface/signal_slot.h"
#include "interface/user_interface_bitmap_block.h"
#include "interface/user_interface_channel.h"
#include "interface/user_interface_controller.h"
#include "interface/user_interface_memory.h"
#include "interface/user_interface_networking.h"
#include "interface/user_interface_text_block.h"
#include "interface/user_interface_utilities.h"
#include "interface/user_interface_widget.h"
#include "interface/user_interface_widget_list.h"
#include "interface/user_interface_widget_list_item.h"
#include "interface/user_interface_widget_window.h"
#include "main/console.h"
#include "main/game_preferences.h"
#include "main/level_definitions.h"
#include "main/levels.h"
#include "math/integer_math.h"
#include "memory/data.h"
#ifdef OPENH2_NATIVE
#include "port/mcc_content.h"
#include "port/port_runtime.h"
#endif

/* ---------- constants */

#define THIS_FILE "\\halo2\\main\\source\\interface\\screens\\screen_custom_game_map_select.cpp"

/* ---------- globals */

bool g_force_multiplayer_maps_unlocked = false;

/* ---------- public code */

c_custom_game_map_list::c_custom_game_map_list(short controller_mask) :
	c_list_widget(controller_mask),
	m_list_items(),
	m_editing_playlist(false),
#ifdef OPENH2_NATIVE
	m_source_stage(false),
#endif
	m_item_selected_slot(this, &c_custom_game_map_list::custom_game_map_selected)
{
	s_data_array *multiplayer_maps = levels_get_multiplayer_map_handles();
	long alloc_count = multiplayer_maps->count;
#ifdef OPENH2_NATIVE
	if (alloc_count < 40) alloc_count = 40;
#endif
	m_list_data = user_interface_data_new_tracked("custom game maps", alloc_count, sizeof(s_level_handle_datum), THIS_FILE, 44);
	match_assert(THIS_FILE, 45, m_list_data!=NULL);
	data_make_valid(m_list_data);

	levels_get_campaign_highest_map_id(_campaign_id_default);
	user_interface_get_highest_completed_solo_level();

#ifdef OPENH2_NATIVE
	populate_map_list();
#else
	c_data_iterator<s_level_handle_datum const> iterator;
	iterator.begin(multiplayer_maps);
	while (iterator.next())
	{
		s_level_handle_datum const *datum = iterator.get_datum();
		long index = datum_new(m_list_data);
		s_level_handle_datum *list_datum = DATUM_GET(m_list_data, index, s_level_handle_datum);
		s_multiplayer_ui_level_definition const *level = levels_get_multiplayer_ui_level(datum->map_id);
		list_datum->requires_unlock = datum->requires_unlock;
		list_datum->map_id = datum->map_id;
		if (level != NULL && level->bitmap.index != NONE)
		{
			user_interface_precache_bitmaps_from_tag(level->bitmap.index);
		}
	}
#endif

	connect(&m_item_selected_signal, &m_item_selected_slot);
}

#ifdef OPENH2_NATIVE
bool c_custom_game_map_list::use_native_source_stage() const
{
	return !m_editing_playlist && !(port_get_config() && port_get_config()->xbox_authentic);
}

void c_custom_game_map_list::populate_source_list()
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

void c_custom_game_map_list::populate_map_list()
{
	data_delete_all(m_list_data);
	if (oh2_map_source_get() == k_oh2_map_source_mcc && mcc_content_is_active())
	{
		s_mcc_mp_map_info const *mcc_maps[64];
		int count = mcc_content_get_mp_maps(mcc_maps, 64);
		if (count > 0)
		{
			for (int i = 0; i < count; i++)
			{
				long index = datum_new(m_list_data);
				if (index != NONE)
				{
					s_level_handle_datum *list_datum = DATUM_GET(m_list_data, index, s_level_handle_datum);
					list_datum->requires_unlock = false;
					list_datum->map_id = (e_map_id)mcc_maps[i]->synthetic_map_id;
				}
			}
			return;
		}
	}
	s_data_array *multiplayer_maps = levels_get_multiplayer_map_handles();
	c_data_iterator<s_level_handle_datum const> iterator;
	iterator.begin(multiplayer_maps);
	while (iterator.next())
	{
		s_level_handle_datum const *datum = iterator.get_datum();
		long index = datum_new(m_list_data);
		if (index != NONE)
		{
			s_level_handle_datum *list_datum = DATUM_GET(m_list_data, index, s_level_handle_datum);
			s_multiplayer_ui_level_definition const *level = levels_get_multiplayer_ui_level(datum->map_id);
			list_datum->requires_unlock = datum->requires_unlock;
			list_datum->map_id = datum->map_id;
			if (level != NULL && level->bitmap.index != NONE)
			{
				user_interface_precache_bitmaps_from_tag(level->bitmap.index);
			}
		}
	}
}

void c_custom_game_map_list::show_source_stage()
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

void c_custom_game_map_list::initialize()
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
	populate_map_list();
#endif
	c_list_widget::initialize();

	if (!m_editing_playlist)
	{
		try_setting_list_to_last_used_profile();
	}
}

void c_custom_game_map_list::try_setting_list_to_last_used_profile()
{
	e_map_id last_map = global_preferences_get_last_used_custom_game_map();
	if (last_map != _map_id_none)
	{
		c_data_iterator<s_level_handle_datum> iterator;
		iterator.begin(m_list_data);
		while (iterator.next())
		{
			s_level_handle_datum *datum = iterator.get_datum();
			s_multiplayer_ui_level_definition const *level_def = levels_get_multiplayer_ui_level(datum->map_id);
			if (level_def && level_def->map_id == last_map)
			{
				restore_focused_list_item_by_datum_index(iterator.get_index());
				break;
			}
		}
	}
}

void c_custom_game_map_list::format_item(c_list_item_widget *item, e_list_item_skin skin)
{
	match_assert(THIS_FILE, 140, item!=NULL);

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
		s_multiplayer_ui_level_definition const *level_def = levels_get_multiplayer_ui_level(datum->map_id);
		if (text != NULL && level_def != NULL)
		{
			text->set_string(multiplayer_ui_level_definition_get_name(level_def));
		}
	}
	else if (text != NULL)
	{
		text->set_string(L"");
	}
}

void c_custom_game_map_list::custom_game_map_selected(s_event_record *const &event, long const &datum_index)
{
	if (datum_index != NONE)
	{
		s_level_handle_datum *datum = DATUM_GET(m_list_data, datum_index, s_level_handle_datum);
#ifdef OPENH2_NATIVE
		if (m_source_stage)
		{
			if ((long)datum->map_id == 1)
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
			populate_map_list();
			reset_list_item_indices();
#ifdef OPENH2_NATIVE
			/* port: clear stale focus before restoring last-used map so child 0 never keeps a ghost highlight */
			for (c_user_interface_widget *c = get_children(); c != NULL; c = c->get_next())
			{
				if (c->has_focus()) c->set_focus(false);
			}
			try_setting_list_to_last_used_profile();
			if (get_children() != NULL && get_focused_child() == NULL)
			{
				transfer_focus_to_child(get_children());
				send_highlighted_signal_for_item(get_children());
			}
			else if (get_focused_child() != NULL)
			{
				send_highlighted_signal_for_item(get_focused_child());
			}
#else
			if (get_children() != NULL)
			{
				transfer_focus_to_child(get_children());
				send_highlighted_signal_for_item(get_children());
			}
			try_setting_list_to_last_used_profile();
#endif
			return;
		}
#endif
		if (m_editing_playlist)
		{
			console_printf("playlist support removed");
			user_interface_go_back_to_screen(get_channel(), get_render_window(), _screen_playlist_edit);
		}
		else
		{
			if (!user_interface_game_settings_set_map(_campaign_id_none, datum->map_id))
			{
				error(_error_silent, "### ERROR unable to change map in game settings");
			}
			get_parent_screen()->transition_out();
		}
	}
	else
	{
		error(_error_silent, "!!! INVALID MAP !!!");
	}
}

#ifdef OPENH2_NATIVE
bool c_screen_custom_game_map_select::handle_event(s_event_record *event)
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

void c_screen_custom_game_map_select::update()
{
	c_bitmap_widget *map_bitmap = try_and_get_nth_bitmap_widget(1);
	c_text_widget *description_text = try_and_get_nth_text_widget(2);
#ifdef OPENH2_NATIVE
	if (m_list.is_source_stage())
	{
		m_header_text.set_string(L"SELECT MAP SOURCE");
		s_level_handle_datum *src_datum = static_cast<s_level_handle_datum *>(datum_try_and_get(m_list.get_list_data(), m_list.get_focused_item_index()));
		bool is_mcc = (src_datum != NULL && (long)src_datum->map_id == 1);
		if (description_text != NULL)
		{
			if (is_mcc)
			{
				description_text->set_string(mcc_content_is_active()
					? L"Halo: MCC Halo 2 maps (h2_maps_win64_dx11) — DETECTED."
					: L"MCC Halo 2 maps not detected. Click LINK MCC DIR in FaberOnline.");
			}
			else
			{
				description_text->set_string(L"Original 2004 Xbox Halo 2 multiplayer maps.");
			}
		}
		if (map_bitmap != NULL)
		{
			s_data_array *mp_maps = levels_get_multiplayer_map_handles();
			long first = mp_maps ? data_next_index(mp_maps, NONE) : NONE;
			if (first != NONE)
			{
				s_level_handle_datum *first_d = DATUM_GET(mp_maps, first, s_level_handle_datum);
				s_multiplayer_ui_level_definition const *first_def = levels_get_multiplayer_ui_level(first_d->map_id);
				if (first_def != NULL)
				{
					map_bitmap->set_bitmap(bitmap_group_try_and_get_bitmap(first_def->bitmap.index, 0));
				}
			}
		}
		c_user_interface_widget::update();
		return;
	}
	else if (m_list.use_native_source_stage())
	{
		m_header_text.set_string(oh2_map_source_get() == k_oh2_map_source_mcc ? L"SELECT MAP - MCC" : L"SELECT MAP - XBOX");
	}
#endif
	s_level_handle_datum *datum = static_cast<s_level_handle_datum *>(datum_try_and_get(m_list.get_list_data(), m_list.get_focused_item_index()));
	if (datum != NULL)
	{
		s_multiplayer_ui_level_definition const *level_definition = levels_get_multiplayer_ui_level(datum->map_id);
		if (level_definition != NULL)
		{
			if (map_bitmap != NULL)
			{
				bitmap_data *bitmap = (level_definition->bitmap.index != NONE)
					? bitmap_group_try_and_get_bitmap(level_definition->bitmap.index, 0)
					: NULL;
#ifdef OPENH2_NATIVE
				if (bitmap == NULL && mcc_content_is_active())
				{
					bitmap = const_cast<bitmap_data *>(mcc_content_get_mp_map_preview_bitmap((int32_t)datum->map_id));
				}
#endif
				map_bitmap->set_bitmap(bitmap);
			}
			if (description_text != NULL)
			{
				description_text->set_string(level_definition->description[get_current_language()]);
			}
		}
	}

	c_user_interface_widget::update();
}
