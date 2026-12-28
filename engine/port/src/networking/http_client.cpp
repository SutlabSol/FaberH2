#include "http_client.h"
#include "port_version.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#include <string>
#include <vector>

static std::wstring utf8_to_wide(char const *s)
{
	if (!s || !s[0]) return L"";
	int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
	if (n <= 1) return L"";
	std::wstring out((size_t)(n - 1), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s, -1, &out[0], n);
	return out;
}

static std::string wide_to_utf8(wchar_t const *w)
{
	if (!w || !w[0]) return "";
	int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
	if (n <= 1) return "";
	std::string out((size_t)(n - 1), '\0');
	WideCharToMultiByte(CP_UTF8, 0, w, -1, &out[0], n, NULL, NULL);
	return out;
}

static std::string query_header_utf8(HINTERNET req, wchar_t const *name)
{
	DWORD sz = 0;
	WinHttpQueryHeaders(req, WINHTTP_QUERY_CUSTOM, name, WINHTTP_NO_OUTPUT_BUFFER, &sz, WINHTTP_NO_HEADER_INDEX);
	if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || sz == 0) return "";
	std::vector<wchar_t> buf(sz / sizeof(wchar_t) + 2, L'\0');
	if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_CUSTOM, name, buf.data(), &sz, WINHTTP_NO_HEADER_INDEX))
		return "";
	return wide_to_utf8(buf.data());
}

bool oh2_http_request(
	char const *method,
	char const *url,
	char const *extra_headers_crlf,
	void const *body,
	size_t body_len,
	oh2_http_response *out_resp,
	unsigned long timeout_ms)
{
	if (!method || !url || !out_resp) return false;
	*out_resp = oh2_http_response{};

	std::wstring wurl = utf8_to_wide(url);
	URL_COMPONENTS uc = {};
	uc.dwStructSize = sizeof(uc);
	wchar_t host[256] = {};
	wchar_t path[1024] = {};
	wchar_t extra[1024] = {};
	uc.lpszHostName = host;
	uc.dwHostNameLength = 256;
	uc.lpszUrlPath = path;
	uc.dwUrlPathLength = 1024;
	uc.lpszExtraInfo = extra;
	uc.dwExtraInfoLength = 1024;
	if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc))
		return false;

	bool is_https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
	bool is_local = (_wcsicmp(host, L"127.0.0.1") == 0 || _wcsicmp(host, L"localhost") == 0 || _wcsicmp(host, L"::1") == 0);
	if (!is_https && !is_local)
	{
		char allow_http[8] = "";
		DWORD an = GetEnvironmentVariableA("HALO_FABER_ALLOW_INSECURE_HTTP", allow_http, (DWORD)sizeof(allow_http));
		if (!(an == 1 && allow_http[0] == '1'))
			return false;
	}

	std::wstring full_path = path[0] ? path : L"/";
	if (extra[0]) full_path += extra;

	DWORD access = is_local ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
	std::wstring user_agent = utf8_to_wide("OpenH2/" OPENH2_VERSION_STRING);
	HINTERNET session = WinHttpOpen(user_agent.c_str(), access, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!session) return false;

	int t = (int)(timeout_ms ? timeout_ms : 5000);
	WinHttpSetTimeouts(session, t, t, t, t);

	HINTERNET conn = WinHttpConnect(session, host, uc.nPort, 0);
	if (!conn)
	{
		WinHttpCloseHandle(session);
		return false;
	}

	std::wstring wmethod = utf8_to_wide(method);
	DWORD flags = is_https ? WINHTTP_FLAG_SECURE : 0;
	HINTERNET req = WinHttpOpenRequest(conn, wmethod.c_str(), full_path.c_str(), NULL,
		WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
	if (!req)
	{
		WinHttpCloseHandle(conn);
		WinHttpCloseHandle(session);
		return false;
	}

	DWORD redir_policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
	WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redir_policy, sizeof(redir_policy));

	std::wstring whdrs = utf8_to_wide(extra_headers_crlf ? extra_headers_crlf : "");
	LPCWSTR hdr_ptr = whdrs.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : whdrs.c_str();
	DWORD hdr_len = whdrs.empty() ? 0 : (DWORD)-1L;

	BOOL ok = WinHttpSendRequest(
		req,
		hdr_ptr, hdr_len,
		(body && body_len > 0) ? (LPVOID)body : WINHTTP_NO_REQUEST_DATA,
		(DWORD)body_len,
		(DWORD)body_len,
		0);
	if (ok) ok = WinHttpReceiveResponse(req, NULL);

	if (ok)
	{
		static size_t const k_max_http_body_bytes = 8u * 1024u * 1024u;
		DWORD status = 0;
		DWORD status_sz = sizeof(status);
		if (WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
			WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_sz, WINHTTP_NO_HEADER_INDEX))
		{
			out_resp->status_code = (int)status;
		}
		out_resp->header_signature = query_header_utf8(req, L"Signature");
		out_resp->header_signature_key = query_header_utf8(req, L"Signature-Key");
		out_resp->header_signature_time = query_header_utf8(req, L"Signature-Time");
		out_resp->header_content_type = query_header_utf8(req, L"Content-Type");

		for (;;)
		{
			DWORD avail = 0;
			if (!WinHttpQueryDataAvailable(req, &avail))
			{
				ok = FALSE;
				out_resp->body.clear();
				break;
			}
			if (avail == 0) break;
			size_t cur = out_resp->body.size();
			if ((size_t)avail > k_max_http_body_bytes - cur)
			{
				ok = FALSE;
				out_resp->body.clear();
				break;
			}
			out_resp->body.resize(cur + (size_t)avail);
			DWORD got = 0;
			if (!WinHttpReadData(req, &out_resp->body[cur], avail, &got))
			{
				ok = FALSE;
				out_resp->body.clear();
				break;
			}
			out_resp->body.resize(cur + (size_t)got);
			if (got == 0) break;
		}
	}

	WinHttpCloseHandle(req);
	WinHttpCloseHandle(conn);
	WinHttpCloseHandle(session);
	return ok != FALSE;
}
