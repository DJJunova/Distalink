/*
 * Distalink core -- minimal blocking HTTPS client on top of the libcurl that the
 * protocol library already links (Schannel, Windows certificate store).
 * Used by the application for the PSN sign-in token exchange.
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#define PSR_CORE_BUILD 1
#include "psr_core.h"

#include <chiaki/common.h>

#include <curl/curl.h>

#include <stdlib.h>
#include <string.h>

#include <windows.h>

#define PSR_HTTP_MAX_BODY (8u * 1024u * 1024u)

typedef struct http_buffer
{
	char *data;
	size_t size;
	size_t capacity;
	int overflow;
} http_buffer;

static INIT_ONCE g_curl_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK curl_init_once(PINIT_ONCE once, PVOID param, PVOID *context)
{
	(void)once;
	(void)param;
	(void)context;
	curl_global_init(CURL_GLOBAL_DEFAULT);
	return TRUE;
}

static size_t http_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
	http_buffer *buffer = userdata;
	size_t bytes = size * nmemb;
	if(buffer->size + bytes > PSR_HTTP_MAX_BODY)
	{
		buffer->overflow = 1;
		return 0;
	}
	if(buffer->size + bytes + 1 > buffer->capacity)
	{
		size_t capacity = buffer->capacity ? buffer->capacity * 2 : 4096;
		while(capacity < buffer->size + bytes + 1)
			capacity *= 2;
		char *grown = realloc(buffer->data, capacity);
		if(!grown)
			return 0;
		buffer->data = grown;
		buffer->capacity = capacity;
	}
	memcpy(buffer->data + buffer->size, ptr, bytes);
	buffer->size += bytes;
	buffer->data[buffer->size] = '\0';
	return bytes;
}

PSR_API int PSR_CALL psr_http_request(const char *method, const char *url, const char *const *headers, size_t header_count,
		const char *body, size_t body_size, int timeout_ms, psr_http_response *response)
{
	if(!response)
		return CHIAKI_ERR_INVALID_DATA;
	memset(response, 0, sizeof(*response));
	if(!method || !url)
		return CHIAKI_ERR_INVALID_DATA;

	InitOnceExecuteOnce(&g_curl_once, curl_init_once, NULL, NULL);

	CURL *curl = curl_easy_init();
	if(!curl)
		return CHIAKI_ERR_MEMORY;

	http_buffer buffer;
	memset(&buffer, 0, sizeof(buffer));
	char error_buffer[CURL_ERROR_SIZE];
	error_buffer[0] = '\0';

	struct curl_slist *header_list = NULL;
	for(size_t i = 0; i < header_count; i++)
	{
		if(!headers[i])
			continue;
		struct curl_slist *appended = curl_slist_append(header_list, headers[i]);
		if(!appended)
		{
			curl_slist_free_all(header_list);
			curl_easy_cleanup(curl);
			return CHIAKI_ERR_MEMORY;
		}
		header_list = appended;
	}

	if(timeout_ms <= 0)
		timeout_ms = 10000;

	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
	curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, (long)timeout_ms);
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, (long)(timeout_ms < 10000 ? timeout_ms : 10000));
	curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error_buffer);
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, http_write_cb);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buffer);
	/* Certificate revocation servers are sometimes unreachable; do not fail then. */
	curl_easy_setopt(curl, CURLOPT_SSL_OPTIONS, (long)CURLSSLOPT_REVOKE_BEST_EFFORT);
	if(header_list)
		curl_easy_setopt(curl, CURLOPT_HTTPHEADER, header_list);

	if(_stricmp(method, "GET") == 0)
		curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
	else
	{
		if(_stricmp(method, "POST") == 0)
			curl_easy_setopt(curl, CURLOPT_POST, 1L);
		else
			curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method);
		curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body ? body : "");
		curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)(body ? body_size : 0));
	}

	CURLcode res = curl_easy_perform(curl);
	int result = CHIAKI_ERR_SUCCESS;
	if(res != CURLE_OK)
	{
		const char *text = error_buffer[0] ? error_buffer : curl_easy_strerror(res);
		if(buffer.overflow)
			text = "response too large";
		strncpy(response->error, text, sizeof(response->error) - 1);
		free(buffer.data);
		result = res == CURLE_OPERATION_TIMEDOUT ? CHIAKI_ERR_TIMEOUT : CHIAKI_ERR_NETWORK;
	}
	else
	{
		long status = 0;
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
		response->status = status;
		if(!buffer.data)
		{
			buffer.data = calloc(1, 1);
			buffer.size = 0;
		}
		response->body = buffer.data;
		response->body_size = buffer.size;
	}

	curl_slist_free_all(header_list);
	curl_easy_cleanup(curl);
	return result;
}

PSR_API void PSR_CALL psr_http_response_free(psr_http_response *response)
{
	if(!response)
		return;
	free(response->body);
	response->body = NULL;
	response->body_size = 0;
}
