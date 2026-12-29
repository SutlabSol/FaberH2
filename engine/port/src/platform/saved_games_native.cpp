#include "cseries/cseries.h"
#include "cseries/async.h"
#include "cseries/async_helpers.h"
#include "cseries/cseries_errors.h"
#include "cache/physical_memory_map.h"
#include "port/port_runtime.h"
#include "save_guard.h"
#include "saved_games/game_state_xbox.h"
#include "saved_games/saved_game_files.h"
#include "saved_games/saved_game_files_async_windows.h"
#include "tag_files/files.h"

#include <xtl.h>
#include <stdio.h>
#include <string.h>
#include <vector>

/* Clean-room native replacement for saved_games/game_state_xbox.cpp and saved_game_files_async_windows.cpp.
 * Uses virtualized file I/O (port_CreateFileA / file_reference) routed to --user-dir (t:\, u:\, n:\).
 */

enum
{
	NUMBER_OF_SAVED_GAME_FILES = 2
};

enum e_saved_game_read_auxilary_state
{
	_saved_game_read_auxilary_state_header = 0,
	_saved_game_read_auxilary_state_data,
	_saved_game_read_auxilary_state_signature
};

enum e_saved_game_write_auxilary_state
{
	_saved_game_write_auxilary_state_open = 0,
	_saved_game_write_auxilary_state_data,
	_saved_game_write_auxilary_state_header,
	_saved_game_write_auxilary_state_signature
};

struct s_saved_game_read_context
{
	void *buffer;
	long size;
	bool non_roamable;
	s_saved_game_io_completion *completion_reference;
};

struct s_saved_game_write_context
{
	void const *buffer;
	long size;
	bool non_roamable;
	s_saved_game_io_completion *completion_reference;
};

#pragma pack(push, 1)
struct s_saved_game_read_auxilary_context
{
	void *header;
	unsigned long header_size;
	void *data;
	unsigned long data_size;
	HANDLE file_handle;
	unsigned long data_bytes_read;
	HANDLE signature_handle;
	s_saved_game_io_completion *completion_reference;
	bool non_roamable;
	char state;
};

struct s_saved_game_write_auxilary_context
{
	e_saved_game_write_auxilary_state state;
	void const *header;
	unsigned long header_size;
	void const *data;
	unsigned long data_size;
	HANDLE file_handle;
	HANDLE signature_handle;
	s_saved_game_io_completion *completion_reference;
	bool non_roamable;
	bool clear_file;
};
#pragma pack(pop)

struct s_saved_game_read_title_data_context
{
	void *buffer;
	long size;
	s_mini_saved_game_io_completion *completion_reference;
};

struct s_saved_game_write_title_data_context
{
	void const *buffer;
	long size;
	s_mini_saved_game_io_completion *completion_reference;
};

static void *g_game_state_buffer = NULL;
static long g_game_state_buffer_size = 0;
static bool g_game_state_file_open = false;
static bool g_game_state_file_valid[NUMBER_OF_SAVED_GAME_FILES] = { false, false };
static HANDLE g_game_state_handles[NUMBER_OF_SAVED_GAME_FILES] = { INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE };

/* ---------- Game state buffer & temporary checkpoint storage (n:\savegame%d.bin) */

void *game_state_allocate_buffer(long cpu_size, long gpu_size)
{
	g_game_state_buffer_size = cpu_size + gpu_size;
	g_game_state_buffer = _physical_memory_malloc(_memory_stage_game_initialize, "game state", g_game_state_buffer_size, 0, __FILE__, __LINE__);
	return g_game_state_buffer;
}

void game_state_set_buffer_protection(void *buffer, long cpu_size, long gpu_size)
{
	XPhysicalProtect(buffer, (SIZE_T)(cpu_size + gpu_size), PAGE_READWRITE);
}

void game_state_free_buffer(void)
{
	if (g_game_state_buffer)
	{
		physical_memory_free(g_game_state_buffer);
		g_game_state_buffer = NULL;
		g_game_state_buffer_size = 0;
	}
}

void game_state_create_or_open_file(void)
{
	if (g_game_state_file_open) return;
	for (short i = 0; i < NUMBER_OF_SAVED_GAME_FILES; i++)
	{
		char filename[64];
		_snprintf_s(filename, sizeof(filename), _TRUNCATE, "n:\\savegame%d.bin", (int)i);
		g_game_state_handles[i] = CreateFileA(filename, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		g_game_state_file_valid[i] = false;
		if (g_game_state_handles[i] == INVALID_HANDLE_VALUE)
		{
			port_log("saved_games: warning - could not open '%s' (err=%lu)", filename, GetLastError());
		}
	}
	g_game_state_file_open = true;
}

void game_state_close_file(void)
{
	if (!g_game_state_file_open) return;
	for (short i = 0; i < NUMBER_OF_SAVED_GAME_FILES; i++)
	{
		if (g_game_state_handles[i] != INVALID_HANDLE_VALUE)
		{
			CloseHandle(g_game_state_handles[i]);
			g_game_state_handles[i] = INVALID_HANDLE_VALUE;
		}
		g_game_state_file_valid[i] = false;
	}
	g_game_state_file_open = false;
}

void game_state_write_to_file(short file_index)
{
	if (file_index < 0 || file_index >= NUMBER_OF_SAVED_GAME_FILES) return;
	if (!g_game_state_buffer || g_game_state_buffer_size <= 0 || !g_game_state_file_open) return;
	HANDLE h = g_game_state_handles[file_index];
	if (h == INVALID_HANDLE_VALUE) return;

	g_game_state_file_valid[file_index] = false;
	DWORD bw = 0;
	if (SetFilePointer(h, 0, NULL, FILE_BEGIN) == 0 &&
		WriteFile(h, g_game_state_buffer, (DWORD)g_game_state_buffer_size, &bw, NULL) &&
		bw == (DWORD)g_game_state_buffer_size)
	{
		g_game_state_file_valid[file_index] = true;
	}
}

bool game_state_file_is_valid(short file_index)
{
	if (file_index < 0 || file_index >= NUMBER_OF_SAVED_GAME_FILES) return false;
	return g_game_state_file_valid[file_index];
}

bool game_state_read_from_file(short file_index)
{
	if (file_index < 0 || file_index >= NUMBER_OF_SAVED_GAME_FILES) return false;
	if (!g_game_state_buffer || g_game_state_buffer_size <= 0 || !g_game_state_file_open) return false;
	if (!g_game_state_file_valid[file_index]) return false;
	HANDLE h = g_game_state_handles[file_index];
	if (h == INVALID_HANDLE_VALUE) return false;

	DWORD br = 0;
	return SetFilePointer(h, 0, NULL, FILE_BEGIN) == 0 &&
		ReadFile(h, g_game_state_buffer, (DWORD)g_game_state_buffer_size, &br, NULL) &&
		br == (DWORD)g_game_state_buffer_size;
}

bool game_state_persistent_storage_exists(long saved_game_file_index)
{
	c_static_string<256> path;
	if (!saved_game_file_get_auxilary_file_path(saved_game_file_index, &path))
		return false;
	return GetFileAttributesA(path.get_string()) != INVALID_FILE_ATTRIBUTES;
}

bool game_state_read_header_from_persistent_storage_nonblocking(long saved_game_file_index, void *header, unsigned long header_size, unsigned long buffer_size, s_saved_game_io_completion *completion)
{
	if (!header || header_size > buffer_size) return false;
	return saved_game_file_read_auxilary_data_nonblocking(saved_game_file_index, header, header_size, NULL, buffer_size - header_size, completion);
}

bool game_state_write_to_persistent_storage_nonblocking(long saved_game_file_index, void *buffer, unsigned long header_size, unsigned long buffer_size, s_saved_game_io_completion *completion)
{
	if (!oh2_persistent_storage_write_args_valid(buffer, header_size, buffer_size)) return false;
	void *header_data = buffer;
	void *remaining_data = buffer ? offset_pointer(buffer, header_size) : NULL;
	return saved_game_file_write_auxilary_data_nonblocking(saved_game_file_index, header_data, header_size, remaining_data, buffer_size - header_size, completion);
}

void game_state_create_persistent_storage(char const *) {}

/* ---------- Helper file read/write with signature */

static void saved_game_read_file_internal(
	s_file_reference *file,
	void *data,
	long data_size,
	bool non_roamable,
	s_mini_saved_game_io_completion *completion)
{
	unsigned long err = 0;
	char host_path[512] = "";
	if (file && port_translate_path(reinterpret_cast<file_reference_info const *>(file)->path, host_path, sizeof(host_path), NULL))
	{
		oh2_save_guard_recover(host_path);
	}
	if (file_open(file, FLAG(_permission_read_bit) | FLAG(_file_open_silent_bit), &err))
	{
		completion->error = _saved_game_file_error_corrupt;
		unsigned long actual_file_size = 0;
		if (file_get_size(file, &actual_file_size) &&
			oh2_save_guard_verify_exact_size((uint64_t)actual_file_size, (uint64_t)data_size, (uint64_t)sizeof(XCALCSIG_SIGNATURE)) &&
			file_read(file, data_size, true, data))
		{
			HANDLE sig_h = XCalculateSignatureBegin(non_roamable ? XCALCSIG_FLAG_NON_ROAMABLE : 0);
			if (sig_h != INVALID_HANDLE_VALUE)
			{
				XCALCSIG_SIGNATURE file_sig = {};
				XCALCSIG_SIGNATURE calc_sig = {};
				XCalculateSignatureUpdate(sig_h, (BYTE *)data, (ULONG)data_size);
				if (XCalculateSignatureEnd(sig_h, &calc_sig) == ERROR_SUCCESS &&
					file_read_from_position(file, data_size, sizeof(file_sig), false, &file_sig) &&
					csmemcmp(&calc_sig, &file_sig, sizeof(calc_sig)) == 0)
				{
					completion->success = true;
					completion->error = _saved_game_file_error_none;
				}
			}
		}
		file_close(file);
	}
}

static void saved_game_write_file_internal(
	s_file_reference *file,
	void const *data,
	long data_size,
	bool non_roamable,
	s_mini_saved_game_io_completion *completion)
{
	unsigned long err = 0;
	char host_path[512] = "";
	bool has_host = file && port_translate_path_ex(reinterpret_cast<file_reference_info const *>(file)->path, true, host_path, sizeof(host_path), NULL);
	if (has_host)
	{
		oh2_save_guard_begin_write(host_path);
	}
	if (!file_exists(file))
	{
		file_create(file);
	}
	if (file_open(file, FLAG(_permission_write_bit), &err))
	{
		completion->error = _saved_game_file_error_need_more_space;
		if (file_write(file, data_size, data))
		{
			HANDLE sig_h = XCalculateSignatureBegin(non_roamable ? XCALCSIG_FLAG_NON_ROAMABLE : 0);
			if (sig_h != INVALID_HANDLE_VALUE)
			{
				XCALCSIG_SIGNATURE sig = {};
				XCalculateSignatureUpdate(sig_h, (BYTE const *)data, (ULONG)data_size);
				if (XCalculateSignatureEnd(sig_h, &sig) == ERROR_SUCCESS &&
					file_write_to_position(file, data_size, sizeof(sig), &sig))
				{
					completion->success = true;
					completion->error = _saved_game_file_error_none;
				}
			}
		}
		file_close(file);
	}
	if (has_host)
	{
		if (completion->success) oh2_save_guard_commit(host_path);
		else oh2_save_guard_rollback(host_path);
	}
}

/* ---------- c_saved_game_metadata_updater */

c_saved_game_metadata_updater::c_saved_game_metadata_updater(e_saved_game_metadata_title_parameter) :
	m_saved_game_file_index(NONE),
	m_update_metadata(false),
	m_unused(false),
	m_title_data(true),
	m_done(NULL),
	m_original_auxilary_file(INVALID_HANDLE_VALUE),
	m_new_auxilary_file(INVALID_HANDLE_VALUE),
	m_auxilary_buffer(NULL),
	m_auxilary_file_size(0),
	m_auxilary_bytes_read(0),
	m_auxilary_bytes_written(0),
	m_state(_update_state_done)
{
	memset(&m_save_file, 0, sizeof(m_save_file));
}

c_saved_game_metadata_updater::c_saved_game_metadata_updater(long idx, s_enumerated_saved_game_file const *orig) :
	m_saved_game_file_index(idx),
	m_update_metadata(false),
	m_unused(false),
	m_title_data(false),
	m_done(NULL),
	m_original_auxilary_file(INVALID_HANDLE_VALUE),
	m_new_auxilary_file(INVALID_HANDLE_VALUE),
	m_auxilary_buffer(NULL),
	m_auxilary_file_size(0),
	m_auxilary_bytes_read(0),
	m_auxilary_bytes_written(0),
	m_state(_update_state_done)
{
	if (orig) m_save_file = *orig;
	else memset(&m_save_file, 0, sizeof(m_save_file));
}

c_saved_game_metadata_updater::c_saved_game_metadata_updater(long idx, s_enumerated_saved_game_file const *orig, wchar_t const *name, c_static_array<unsigned char, 131072> *buf, bool volatile *done) :
	m_saved_game_file_index(idx),
	m_new_display_name(name),
	m_original_directory_path(orig ? orig->directory_path.get_string() : ""),
	m_update_metadata(true),
	m_unused(false),
	m_title_data(false),
	m_done(done),
	m_original_auxilary_file(INVALID_HANDLE_VALUE),
	m_new_auxilary_file(INVALID_HANDLE_VALUE),
	m_auxilary_buffer(buf),
	m_auxilary_file_size(INVALID_FILE_SIZE),
	m_auxilary_bytes_read(0),
	m_auxilary_bytes_written(0),
	m_state(_update_state_create_saved_game)
{
	if (orig) m_save_file = *orig;
	else memset(&m_save_file, 0, sizeof(m_save_file));
}

bool c_saved_game_metadata_updater::create_saved_game()
{
	bool success = false;
	e_saved_game_file_type type = type_from_saved_game_file_index(m_saved_game_file_index);
	e_language display_language = get_current_language();
	c_static_wchar_string<128> display_name;
	char directory_path[256] = "";

	get_saved_game_full_display_name(m_new_display_name, type, display_language, &display_name);

	e_memory_unit memory_unit = memory_unit_from_saved_game_file_index(m_saved_game_file_index);
	char drive[8];
	DWORD error_code = XCreateSaveGame(
		saved_game_files_build_ascii_memory_unit_pathname(memory_unit, drive, sizeof(drive)),
		display_name,
		CREATE_NEW,
		0,
		directory_path,
		sizeof(directory_path));

	if (error_code == ERROR_SUCCESS)
	{
		c_static_string<256> full_file_path;
		c_static_string<20> new_directory_path(directory_path);
		s_file_reference file;
		unsigned long err = 0;

		get_saved_game_full_path(new_directory_path, type, &full_file_path);
		if (file_reference_create_from_path(&file, full_file_path, false) &&
			file_create(&file) &&
			file_open(&file, FLAG(_permission_write_bit), &err))
		{
			long size = saved_game_file_size(type);
			if (file_set_eof(&file, size))
			{
				m_save_file.directory_path = new_directory_path;
				success = true;
			}
			file_close(&file);
		}
	}

	return success;
}

bool c_saved_game_metadata_updater::update_metadata_image()
{
	e_saved_game_file_type type = type_from_saved_game_file_index(m_saved_game_file_index);
	return saved_game_create_metadata_image(m_save_file.directory_path, type);
}

bool c_saved_game_metadata_updater::create_auxilary_data(bool *out_start_auxilary_copy)
{
	if (!out_start_auxilary_copy) return false;
	bool success = false;
	c_static_string<256> orig_aux(m_original_directory_path);
	orig_aux.append("auxilary.bin");
	m_original_auxilary_file = CreateFileA(orig_aux.get_string(), GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);

	if (m_original_auxilary_file == INVALID_HANDLE_VALUE)
	{
		*out_start_auxilary_copy = false;
		success = true;
	}
	else
	{
		c_static_string<256> new_aux(m_save_file.directory_path);
		new_aux.append("auxilary.bin");
		m_new_auxilary_file = CreateFileA(new_aux.get_string(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
		if (m_new_auxilary_file != INVALID_HANDLE_VALUE)
		{
			m_auxilary_file_size = GetFileSize(m_original_auxilary_file, NULL);
			if (m_auxilary_file_size != INVALID_FILE_SIZE)
			{
				SetFilePointer(m_new_auxilary_file, m_auxilary_file_size, NULL, FILE_BEGIN);
				if (GetLastError() == ERROR_SUCCESS && SetEndOfFile(m_new_auxilary_file))
				{
					*out_start_auxilary_copy = true;
					success = true;
				}
			}
		}
	}

	if (!success)
	{
		cleanup_files();
	}
	return success;
}

bool c_saved_game_metadata_updater::read_auxilary_data()
{
	if (!m_auxilary_buffer || m_auxilary_bytes_read >= m_auxilary_file_size) return false;
	unsigned long copy_size = MIN((unsigned long)m_auxilary_buffer->get_count(), m_auxilary_file_size - m_auxilary_bytes_read);
	unsigned long bytes_read = 0;
	if (SetFilePointer(m_original_auxilary_file, m_auxilary_bytes_read, NULL, FILE_BEGIN) == m_auxilary_bytes_read &&
		ReadFile(m_original_auxilary_file, m_auxilary_buffer->get_elements(), copy_size, &bytes_read, NULL) &&
		copy_size == bytes_read)
	{
		m_auxilary_bytes_read += bytes_read;
		return true;
	}
	return false;
}

bool c_saved_game_metadata_updater::write_auxilary_data()
{
	if (!m_auxilary_buffer || m_auxilary_bytes_written >= m_auxilary_file_size) return false;
	unsigned long copy_size = MIN((unsigned long)m_auxilary_buffer->get_count(), m_auxilary_file_size - m_auxilary_bytes_written);
	unsigned long bytes_written = 0;
	if (SetFilePointer(m_new_auxilary_file, m_auxilary_bytes_written, NULL, FILE_BEGIN) == m_auxilary_bytes_written &&
		WriteFile(m_new_auxilary_file, m_auxilary_buffer->get_elements(), copy_size, &bytes_written, NULL) &&
		copy_size == bytes_written)
	{
		m_auxilary_bytes_written += bytes_written;
		return true;
	}
	return false;
}

void c_saved_game_metadata_updater::cleanup_old_save(bool success)
{
	e_memory_unit memory_unit = memory_unit_from_saved_game_file_index(m_saved_game_file_index);
	e_saved_game_file_type type = type_from_saved_game_file_index(m_saved_game_file_index);
	char drive[8];
	saved_game_files_build_ascii_memory_unit_pathname(memory_unit, drive, sizeof(drive));

	if (success)
	{
		c_static_wchar_string<128> full_display_name;
		get_saved_game_full_display_name(m_save_file.display_name, type, m_save_file.original_language, &full_display_name);
		XDeleteSaveGame(drive, full_display_name);
		m_save_file.display_name.set(m_new_display_name);
		m_save_file.original_language = get_current_language();
		update_cached_saved_game_file_entry(m_saved_game_file_index, &m_save_file);
	}
	else
	{
		c_static_wchar_string<128> full_display_name;
		get_saved_game_full_display_name(m_new_display_name, type, get_current_language(), &full_display_name);
		XDeleteSaveGame(drive, full_display_name);
	}

	if (m_done) *m_done = true;
}

void c_saved_game_metadata_updater::cleanup_files()
{
	if (m_original_auxilary_file != INVALID_HANDLE_VALUE)
	{
		CloseHandle(m_original_auxilary_file);
		m_original_auxilary_file = INVALID_HANDLE_VALUE;
	}
	if (m_new_auxilary_file != INVALID_HANDLE_VALUE)
	{
		CloseHandle(m_new_auxilary_file);
		m_new_auxilary_file = INVALID_HANDLE_VALUE;
	}
}

bool c_saved_game_metadata_updater::update(e_saved_game_file_error *out_file_error)
{
	bool done = false;
	if (!out_file_error) return true;
	*out_file_error = _saved_game_file_error_none;

	switch (m_state)
	{
	case _update_state_create_saved_game:
		if (create_saved_game()) m_state = _update_state_update_metadata_image;
		else *out_file_error = _saved_game_file_error_need_more_space;
		break;

	case _update_state_update_metadata_image:
		update_metadata_image();
		m_state = _update_state_create_auxilary_data;
		break;

	case _update_state_create_auxilary_data:
	{
		bool start_copy = false;
		if (create_auxilary_data(&start_copy))
		{
			if (start_copy)
			{
				m_auxilary_bytes_read = 0;
				m_auxilary_bytes_written = 0;
				m_state = _update_state_read_auxilary_data;
			}
			else
			{
				m_state = _update_state_cleanup_old_save;
			}
		}
		else
		{
			*out_file_error = _saved_game_file_error_need_more_space;
		}
		break;
	}

	case _update_state_read_auxilary_data:
		if (read_auxilary_data()) m_state = _update_state_write_auxilary_data;
		else *out_file_error = _saved_game_file_error_unknown;
		break;

	case _update_state_write_auxilary_data:
		if (write_auxilary_data())
		{
			if (m_auxilary_file_size > m_auxilary_bytes_written)
				m_state = _update_state_read_auxilary_data;
			else
			{
				cleanup_files();
				m_state = _update_state_cleanup_old_save;
			}
		}
		else
		{
			*out_file_error = _saved_game_file_error_unknown;
		}
		break;

	case _update_state_cleanup_old_save:
		cleanup_old_save(true);
		m_state = _update_state_done;
		break;

	case _update_state_done:
		done = true;
		break;
	}

	if (*out_file_error != _saved_game_file_error_none)
	{
		cleanup_files();
		cleanup_old_save(false);
	}
	return done;
}

void c_saved_game_metadata_updater::get_full_file_path(c_static_string<256> *out_full_path)
{
	if (!out_full_path) return;
	if (m_title_data)
	{
		out_full_path->set("t:\\blam");
	}
	else
	{
		get_saved_game_full_path(m_save_file.directory_path, m_save_file.type, out_full_path);
	}
}

c_saved_game_metadata_updater *get_metadata_updater_pointer(s_saved_game_io_completion *completion)
{
	if (!completion) return NULL;
	return (c_saved_game_metadata_updater *)completion->full_path;
}

/* ---------- Async queue callbacks */

static e_async_completion saved_game_read_async_callback(s_async_task *, void *data, long data_size)
{
	if (data_size != sizeof(s_saved_game_read_context)) return _async_completion_done;
	s_saved_game_read_context *ctx = (s_saved_game_read_context *)data;
	s_file_reference file;
	ctx->completion_reference->success = false;
	ctx->completion_reference->error = _saved_game_file_error_unknown;
	if (file_reference_create_from_path(&file, ctx->completion_reference->full_path, false))
	{
		saved_game_read_file_internal(&file, ctx->buffer, ctx->size, ctx->non_roamable, ctx->completion_reference);
	}
	ctx->completion_reference->progress = 1.0f;
	return _async_completion_done;
}

bool saved_game_async_queue_read(char const *full_path, void *buffer, long size, bool non_roamable, s_saved_game_io_completion *completion)
{
	if (!full_path || !completion) return false;
	s_saved_game_read_context ctx;
	ctx.buffer = buffer;
	ctx.size = size;
	ctx.non_roamable = non_roamable;
	ctx.completion_reference = completion;

	completion->cancel = false;
	completion->success = false;
	completion->error = _saved_game_file_error_unknown;
	completion->progress = -1.0f;
	csstrnzcpy(completion->full_path, full_path, sizeof(completion->full_path));

	return async_queue_simple_callback(saved_game_read_async_callback, &ctx, sizeof(ctx), _async_priority_important_non_blocking, &completion->done) != INVALID_ASYNC_TASK_ID;
}

static e_async_completion saved_game_write_async_callback(s_async_task *, void *data, long data_size)
{
	if (data_size != sizeof(s_saved_game_write_context)) return _async_completion_done;
	s_saved_game_write_context *ctx = (s_saved_game_write_context *)data;
	c_saved_game_metadata_updater *updater = get_metadata_updater_pointer(ctx->completion_reference);
	e_async_completion result = _async_completion_retry;
	e_saved_game_file_error file_error = _saved_game_file_error_none;

	if (updater && updater->update(&file_error))
	{
		result = _async_completion_done;
		if (file_error == _saved_game_file_error_none)
		{
			ctx->completion_reference->error = _saved_game_file_error_unknown;
			c_static_string<256> full_file_path;
			s_file_reference file;
			updater->get_full_file_path(&full_file_path);
			if (file_reference_create_from_path(&file, full_file_path, false))
			{
				saved_game_write_file_internal(&file, ctx->buffer, ctx->size, ctx->non_roamable, ctx->completion_reference);
			}
		}
		else
		{
			ctx->completion_reference->error = file_error;
		}
	}
	else if (file_error != _saved_game_file_error_none)
	{
		result = _async_completion_done;
		ctx->completion_reference->error = file_error;
	}
	else if (!updater)
	{
		result = _async_completion_done;
	}
	if (result == _async_completion_done)
	{
		ctx->completion_reference->progress = 1.0f;
	}
	return result;
}

bool saved_game_async_queue_write(c_saved_game_metadata_updater *metadata_updater, void const *buffer, long size, bool non_roamable, s_saved_game_io_completion *completion)
{
	if (!metadata_updater || !completion) return false;
	s_saved_game_write_context ctx;
	ctx.buffer = buffer;
	ctx.size = size;
	ctx.non_roamable = non_roamable;
	ctx.completion_reference = completion;

	completion->cancel = false;
	completion->success = false;
	completion->error = _saved_game_file_error_unknown;
	completion->progress = -1.0f;

	return async_queue_simple_callback(saved_game_write_async_callback, &ctx, sizeof(ctx), _async_priority_important_non_blocking, &completion->done) != INVALID_ASYNC_TASK_ID;
}

bool saved_game_queue_callback(e_async_completion (*callback)(s_async_task *, void *, long), void *data, long data_size, bool volatile *done)
{
	if (!callback || !done) return false;
	return async_queue_simple_callback(callback, data, data_size, _async_priority_important_non_blocking, done) != INVALID_ASYNC_TASK_ID;
}

static e_async_completion saved_game_read_auxilary_async_callback(s_async_task *task, void *data, long data_size)
{
	if (data_size != sizeof(s_saved_game_read_auxilary_context)) return _async_completion_done;
	s_saved_game_read_auxilary_context *ctx = (s_saved_game_read_auxilary_context *)data;
	real total_size = (real)(ctx->header_size + ctx->data_size + sizeof(XCALCSIG_SIGNATURE));
	if (total_size < 1.0f) total_size = 1.0f;
	e_async_completion result = _async_completion_done;
	ctx->completion_reference->error = _saved_game_file_error_unknown;

	if (!ctx->completion_reference->cancel)
	{
		switch (ctx->state)
		{
		case _saved_game_read_auxilary_state_header:
		{
			unsigned long bytes_read = 0;
			char host_aux[512] = "";
			if (port_translate_path(ctx->completion_reference->full_path, host_aux, sizeof(host_aux), NULL))
			{
				oh2_save_guard_recover(host_aux);
			}
			ctx->file_handle = CreateFileA(ctx->completion_reference->full_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
			LARGE_INTEGER aux_fsz = {};
			uint64_t expected_payload = (uint64_t)ctx->header_size + (uint64_t)ctx->data_size;
			if (ctx->file_handle != INVALID_HANDLE_VALUE &&
				GetFileSizeEx(ctx->file_handle, &aux_fsz) && aux_fsz.QuadPart >= 0 &&
				oh2_save_guard_verify_exact_size((uint64_t)aux_fsz.QuadPart, expected_payload, (uint64_t)sizeof(XCALCSIG_SIGNATURE)) &&
				(ctx->header_size == 0 ||
					(ReadFile(ctx->file_handle, ctx->header, ctx->header_size, &bytes_read, NULL) && bytes_read == ctx->header_size)))
			{
				ctx->signature_handle = XCalculateSignatureBegin(ctx->non_roamable ? XCALCSIG_FLAG_NON_ROAMABLE : 0);
				if (ctx->signature_handle != INVALID_HANDLE_VALUE &&
					(ctx->header_size == 0 ||
						XCalculateSignatureUpdate(ctx->signature_handle, (BYTE *)ctx->header, ctx->header_size) == ERROR_SUCCESS))
				{
					ctx->completion_reference->progress = (real)ctx->header_size / total_size;
					ctx->state = _saved_game_read_auxilary_state_data;
					result = _async_completion_retry;
				}
			}
			break;
		}

		case _saved_game_read_auxilary_state_data:
			if (ctx->data_bytes_read < ctx->data_size)
			{
				if (ctx->data)
				{
					void *read_buffer = offset_pointer(ctx->data, ctx->data_bytes_read);
					unsigned long size = ctx->data_size - ctx->data_bytes_read;
					unsigned long file_offset = ctx->header_size + ctx->data_bytes_read;
					unsigned long bytes_read = 0;
					if (SetFilePointer(ctx->file_handle, file_offset, NULL, FILE_BEGIN) == file_offset &&
						ReadFile(ctx->file_handle, read_buffer, size, &bytes_read, NULL) &&
						bytes_read == size &&
						XCalculateSignatureUpdate(ctx->signature_handle, (BYTE *)read_buffer, bytes_read) == ERROR_SUCCESS)
					{
						ctx->data_bytes_read += bytes_read;
						if (ctx->data_bytes_read >= ctx->data_size)
							ctx->state = _saved_game_read_auxilary_state_signature;
						ctx->completion_reference->progress = (real)(ctx->header_size + ctx->data_bytes_read) / total_size;
						result = _async_completion_retry;
					}
				}
				else
				{
					/* Header verification: hash up to 1 MB per callback pass with a 256 KB buffer to avoid stalling Continue Campaign. */
					unsigned long const k_chunk = 262144u;
					unsigned long const k_pass_budget = 1048576u;
					std::vector<BYTE> scratch(k_chunk);
					unsigned long pass_done = 0;
					bool ok = true;
					while (ok && ctx->data_bytes_read < ctx->data_size && pass_done < k_pass_budget)
					{
						unsigned long rem = ctx->data_size - ctx->data_bytes_read;
						unsigned long want = (rem < k_chunk) ? rem : k_chunk;
						unsigned long file_offset = ctx->header_size + ctx->data_bytes_read;
						unsigned long bytes_read = 0;
						if (SetFilePointer(ctx->file_handle, file_offset, NULL, FILE_BEGIN) == file_offset &&
							ReadFile(ctx->file_handle, scratch.data(), want, &bytes_read, NULL) &&
							bytes_read == want &&
							XCalculateSignatureUpdate(ctx->signature_handle, scratch.data(), bytes_read) == ERROR_SUCCESS)
						{
							ctx->data_bytes_read += bytes_read;
							pass_done += bytes_read;
						}
						else
						{
							ok = false;
						}
					}
					if (ok)
					{
						if (ctx->data_bytes_read >= ctx->data_size)
							ctx->state = _saved_game_read_auxilary_state_signature;
						ctx->completion_reference->progress = (real)(ctx->header_size + ctx->data_bytes_read) / total_size;
						result = _async_completion_retry;
					}
					else
					{
						port_log("saved_games: auxilary read failed at %lu/%lu (%s)",
							ctx->data_bytes_read, ctx->data_size, ctx->completion_reference->full_path);
					}
				}
			}
			else
			{
				ctx->state = _saved_game_read_auxilary_state_signature;
				result = _async_completion_retry;
			}
			break;

		case _saved_game_read_auxilary_state_signature:
		{
			XCALCSIG_SIGNATURE file_sig = {};
			XCALCSIG_SIGNATURE data_sig = {};
			unsigned long bytes_read = 0;
			unsigned long sig_offset = ctx->header_size + ctx->data_size;
			if (SetFilePointer(ctx->file_handle, sig_offset, NULL, FILE_BEGIN) == sig_offset &&
				ReadFile(ctx->file_handle, &file_sig, sizeof(file_sig), &bytes_read, NULL) &&
				bytes_read == sizeof(file_sig))
			{
				if (XCalculateSignatureEnd(ctx->signature_handle, &data_sig) == ERROR_SUCCESS)
				{
					bool ok = (csmemcmp(&data_sig, &file_sig, sizeof(data_sig)) == 0);
					ctx->completion_reference->success = ok;
					ctx->completion_reference->error = ok ? _saved_game_file_error_none : _saved_game_file_error_corrupt;
					port_log("saved_games: auxilary read %s (%lu bytes, %s)",
						ok ? "OK" : "CORRUPT", ctx->data_size, ctx->completion_reference->full_path);
				}
				ctx->signature_handle = INVALID_HANDLE_VALUE;
			}
			ctx->completion_reference->progress = 1.0f;
			break;
		}
		default:
			break;
		}
	}

	if (result == _async_completion_done)
	{
		if (ctx->file_handle != INVALID_HANDLE_VALUE) CloseHandle(ctx->file_handle);
		if (ctx->signature_handle != INVALID_HANDLE_VALUE) XCalculateSignatureEnd(ctx->signature_handle, NULL);
	}
	return result;
}

bool saved_game_async_queue_auxilary_read(char const *full_path, void *header, long header_size, void *data, long data_size, bool non_roamable, s_saved_game_io_completion *completion)
{
	if (!full_path || !completion || header_size < 0 || data_size < 0) return false;
	if ((uint64_t)header_size + (uint64_t)data_size > (uint64_t)0x7FFFFFFFu - sizeof(XCALCSIG_SIGNATURE)) return false;
	if (header_size > 0 && !header) return false;
	s_saved_game_read_auxilary_context ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.header = header;
	ctx.header_size = (unsigned long)header_size;
	ctx.data = data;
	ctx.data_size = (unsigned long)data_size;
	ctx.file_handle = INVALID_HANDLE_VALUE;
	ctx.data_bytes_read = 0;
	ctx.signature_handle = INVALID_HANDLE_VALUE;
	ctx.completion_reference = completion;
	ctx.non_roamable = non_roamable;
	ctx.state = _saved_game_read_auxilary_state_header;

	completion->cancel = false;
	completion->success = false;
	completion->progress = 0.0f;
	completion->error = _saved_game_file_error_unknown;
	csstrnzcpy(completion->full_path, full_path, sizeof(completion->full_path));

	return async_queue_simple_callback(saved_game_read_auxilary_async_callback, &ctx, sizeof(ctx), _async_priority_important_non_blocking, &completion->done) != INVALID_ASYNC_TASK_ID;
}

static e_async_completion saved_game_write_auxilary_async_callback(s_async_task *task, void *data, long data_size)
{
	if (data_size != sizeof(s_saved_game_write_auxilary_context)) return _async_completion_done;
	s_saved_game_write_auxilary_context *ctx = (s_saved_game_write_auxilary_context *)data;
	e_async_completion result = _async_completion_done;
	ctx->completion_reference->error = _saved_game_file_error_unknown;

	switch (ctx->state)
	{
	case _saved_game_write_auxilary_state_open:
	{
		char host_aux[512] = "";
		if (port_translate_path_ex(ctx->completion_reference->full_path, true, host_aux, sizeof(host_aux), NULL))
		{
			oh2_save_guard_begin_write(host_aux);
		}
		ctx->file_handle = CreateFileA(ctx->completion_reference->full_path, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, 0, NULL);
	}
		if (ctx->file_handle != INVALID_HANDLE_VALUE)
		{
			if (ctx->clear_file)
			{
				unsigned long file_size = GetFileSize(ctx->file_handle, NULL);
				if (file_size != INVALID_FILE_SIZE)
				{
					unsigned long required_size = ctx->header_size + ctx->data_size + sizeof(XCALCSIG_SIGNATURE);
					if (file_size >= required_size)
					{
						ctx->completion_reference->error = _saved_game_file_error_none;
						ctx->completion_reference->success = true;
						break;
					}
					ctx->state = _saved_game_write_auxilary_state_data;
				}
			}
			else
			{
				ctx->signature_handle = XCalculateSignatureBegin(ctx->non_roamable ? XCALCSIG_FLAG_NON_ROAMABLE : 0);
				if (ctx->signature_handle != INVALID_HANDLE_VALUE &&
					(ctx->header_size == 0 ||
						XCalculateSignatureUpdate(ctx->signature_handle, (BYTE const *)ctx->header, ctx->header_size) == ERROR_SUCCESS))
				{
					ctx->state = _saved_game_write_auxilary_state_data;
				}
			}

			void *write_buffer = async_get_buffer(task, NULL);
			unsigned long buffer_size = async_get_buffer_size();
			if (write_buffer && buffer_size > 0)
			{
				csmemset(write_buffer, 0, MIN(buffer_size, ctx->header_size));
				bool ok = true;
				for (unsigned long offset = 0; offset < ctx->header_size && ok; offset += buffer_size)
				{
					unsigned long bytes_to_write = MIN(ctx->header_size - offset, buffer_size);
					unsigned long bytes_written = 0;
					ok = (SetFilePointer(ctx->file_handle, offset, NULL, FILE_BEGIN) == offset &&
						WriteFile(ctx->file_handle, write_buffer, bytes_to_write, &bytes_written, NULL) &&
						bytes_written == bytes_to_write);
				}
				if (ok) result = _async_completion_retry;
			}
		}
		break;

	case _saved_game_write_auxilary_state_data:
		if (ctx->clear_file)
		{
			void *write_buffer = async_get_buffer(task, NULL);
			long buffer_size = (long)async_get_buffer_size();
			if (!write_buffer || buffer_size <= 0) break;
			unsigned long total = ctx->header_size + ctx->data_size;
			long offset = (long)total - buffer_size;
			if (offset < 0) offset = 0;
			unsigned long write_size = MIN(total - (unsigned long)offset, (unsigned long)buffer_size);
			unsigned long bytes_written = 0;
			csmemset(write_buffer, 0, (size_t)buffer_size);
			if (SetFilePointer(ctx->file_handle, (LONG)offset, NULL, FILE_BEGIN) == (DWORD)offset &&
				WriteFile(ctx->file_handle, write_buffer, write_size, &bytes_written, NULL) &&
				bytes_written == write_size)
			{
				ctx->state = _saved_game_write_auxilary_state_header;
				result = _async_completion_retry;
			}
		}
		else
		{
			unsigned long bytes_written = 0;
			if (SetFilePointer(ctx->file_handle, ctx->header_size, NULL, FILE_BEGIN) == ctx->header_size &&
				(ctx->data_size == 0 ||
					(WriteFile(ctx->file_handle, ctx->data, ctx->data_size, &bytes_written, NULL) &&
						bytes_written == ctx->data_size &&
						XCalculateSignatureUpdate(ctx->signature_handle, (BYTE const *)ctx->data, bytes_written) == ERROR_SUCCESS)))
			{
				ctx->state = _saved_game_write_auxilary_state_header;
				result = _async_completion_retry;
			}
		}
		break;

	case _saved_game_write_auxilary_state_header:
		if (ctx->clear_file)
		{
			ctx->state = _saved_game_write_auxilary_state_signature;
			result = _async_completion_retry;
		}
		else
		{
			unsigned long bytes_written = 0;
			if (SetFilePointer(ctx->file_handle, 0, NULL, FILE_BEGIN) == 0 &&
				(ctx->header_size == 0 ||
					(WriteFile(ctx->file_handle, ctx->header, ctx->header_size, &bytes_written, NULL) &&
						bytes_written == ctx->header_size)))
			{
				ctx->state = _saved_game_write_auxilary_state_signature;
				result = _async_completion_retry;
			}
		}
		break;

	case _saved_game_write_auxilary_state_signature:
	{
		XCALCSIG_SIGNATURE sig = {};
		bool sig_ok = true;
		if (!ctx->clear_file)
		{
			sig_ok = (XCalculateSignatureEnd(ctx->signature_handle, &sig) == ERROR_SUCCESS);
			ctx->signature_handle = INVALID_HANDLE_VALUE;
		}
		unsigned long sig_offset = ctx->header_size + ctx->data_size;
		unsigned long bytes_written = 0;
		if (sig_ok &&
			SetFilePointer(ctx->file_handle, sig_offset, NULL, FILE_BEGIN) == sig_offset &&
			WriteFile(ctx->file_handle, &sig, sizeof(sig), &bytes_written, NULL) &&
			bytes_written == sizeof(sig))
		{
			ctx->completion_reference->error = _saved_game_file_error_none;
			ctx->completion_reference->success = true;
		}
		break;
	}
	default:
		break;
	}

	if (result == _async_completion_done)
	{
		if (ctx->file_handle != INVALID_HANDLE_VALUE)
		{
			if (ctx->completion_reference->success) FlushFileBuffers(ctx->file_handle);
			CloseHandle(ctx->file_handle);
		}
		if (ctx->signature_handle != INVALID_HANDLE_VALUE) XCalculateSignatureEnd(ctx->signature_handle, NULL);
		char host_aux[512] = "";
		if (port_translate_path_ex(ctx->completion_reference->full_path, true, host_aux, sizeof(host_aux), NULL))
		{
			if (ctx->completion_reference->success) oh2_save_guard_commit(host_aux);
			else oh2_save_guard_rollback(host_aux);
		}
		ctx->completion_reference->progress = 1.0f;
	}
	return result;
}

bool saved_game_async_queue_auxilary_write(char const *full_path, void const *header, long header_size, void const *data, long data_size, bool non_roamable, s_saved_game_io_completion *completion)
{
	if (!full_path || !completion) return false;
	s_saved_game_write_auxilary_context ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.state = _saved_game_write_auxilary_state_open;
	ctx.header = header;
	ctx.header_size = (unsigned long)header_size;
	ctx.data = data;
	ctx.data_size = (unsigned long)data_size;
	ctx.file_handle = INVALID_HANDLE_VALUE;
	ctx.signature_handle = INVALID_HANDLE_VALUE;
	ctx.completion_reference = completion;
	ctx.non_roamable = non_roamable;
	ctx.clear_file = (header == NULL);

	completion->cancel = false;
	completion->success = false;
	completion->progress = -1.0f;
	completion->error = _saved_game_file_error_unknown;
	csstrnzcpy(completion->full_path, full_path, sizeof(completion->full_path));

	return async_queue_simple_callback(saved_game_write_auxilary_async_callback, &ctx, sizeof(ctx), _async_priority_important_non_blocking, &completion->done) != INVALID_ASYNC_TASK_ID;
}

static e_async_completion saved_game_read_title_data_async_callback(s_async_task *, void *data, long data_size)
{
	if (data_size != sizeof(s_saved_game_read_title_data_context)) return _async_completion_done;
	s_saved_game_read_title_data_context *ctx = (s_saved_game_read_title_data_context *)data;
	s_file_reference file;
	if (file_reference_create_from_path(&file, "t:\\blam", false))
	{
		saved_game_read_file_internal(&file, ctx->buffer, ctx->size, true, ctx->completion_reference);
		if (!ctx->completion_reference->success)
		{
			csmemset(ctx->buffer, 0, ctx->size);
			saved_game_write_file_internal(&file, ctx->buffer, ctx->size, true, ctx->completion_reference);
		}
	}
	return _async_completion_done;
}

bool saved_game_async_queue_title_read(void *buffer, long size, s_mini_saved_game_io_completion *completion)
{
	if (!completion) return false;
	s_saved_game_read_title_data_context ctx;
	ctx.buffer = buffer;
	ctx.size = size;
	ctx.completion_reference = completion;

	completion->cancel = false;
	completion->success = false;
	completion->error = _saved_game_file_error_unknown;

	return async_queue_simple_callback(saved_game_read_title_data_async_callback, &ctx, sizeof(ctx), _async_priority_important_non_blocking, &completion->done) != INVALID_ASYNC_TASK_ID;
}

static e_async_completion saved_game_write_title_data_async_callback(s_async_task *, void *data, long data_size)
{
	if (data_size != sizeof(s_saved_game_write_title_data_context)) return _async_completion_done;
	s_saved_game_write_title_data_context *ctx = (s_saved_game_write_title_data_context *)data;
	s_file_reference file;
	if (file_reference_create_from_path(&file, "t:\\blam", false))
	{
		saved_game_write_file_internal(&file, ctx->buffer, ctx->size, true, ctx->completion_reference);
	}
	return _async_completion_done;
}

bool saved_game_async_queue_title_write(void const *buffer, long size, s_mini_saved_game_io_completion *completion)
{
	if (!completion) return false;
	s_saved_game_write_title_data_context ctx;
	ctx.buffer = buffer;
	ctx.size = size;
	ctx.completion_reference = completion;

	completion->cancel = false;
	completion->success = false;
	completion->error = _saved_game_file_error_unknown;

	return async_queue_simple_callback(saved_game_write_title_data_async_callback, &ctx, sizeof(ctx), _async_priority_important_non_blocking, &completion->done) != INVALID_ASYNC_TASK_ID;
}
