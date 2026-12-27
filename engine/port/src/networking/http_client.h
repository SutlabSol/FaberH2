#ifndef __OPENH2_HTTP_CLIENT_H__
#define __OPENH2_HTTP_CLIENT_H__
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>

struct oh2_http_response
{
	int status_code;
	std::string body;
	std::string header_signature;
	std::string header_signature_key;
	std::string header_signature_time;
	std::string header_content_type;
};

bool oh2_http_request(
	char const *method,
	char const *url,
	char const *extra_headers_crlf,
	void const *body,
	size_t body_len,
	oh2_http_response *out_resp,
	unsigned long timeout_ms = 5000);

#endif // __OPENH2_HTTP_CLIENT_H__
