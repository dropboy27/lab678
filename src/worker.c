#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <zmq.h>
#include <string.h>



static int find_match(const char *text, size_t text_size, const char *pattern, size_t pattern_size, size_t start)
{
    if (pattern_size == 0 || pattern_size > text_size)
    {
        return -1;
    }

    for (size_t position = start; position <= text_size - pattern_size; position++)
    {
        if (memcmp(text + position, pattern, pattern_size) == 0)
        {
            return (int)position;
        }
    }

    return -1;
}


static char *build_search_result(const char *text, size_t text_size, const char *pattern, size_t pattern_size)
{
    const size_t position_space = 32;
    size_t capacity = position_space;
    size_t length = 0;

    char *result = malloc(capacity);
    if (result == NULL)
    {
        return NULL;
    }

    int position = find_match(text, text_size, pattern, pattern_size, 0);

    while (position != -1)
    {
        if (capacity - length < position_space)
        {
            capacity *= 2;
            char *new_result = realloc(result, capacity);
            if (new_result == NULL)
            {
                free(result);
                return NULL;
            }

            result = new_result;
        }

        if (length > 0)
        {
            result[length] = ';';
            length++;
        }

        int written = snprintf(result + length, capacity - length, "%d", position);
        if (written < 0)
        {
            free(result);
            return NULL;
        }

        length += (size_t)written;
        position = find_match(text, text_size, pattern, pattern_size, (size_t)position + 1);
    }

    if (length == 0)
    {
        memcpy(result, "-1", sizeof("-1"));
    }

    return result;
}



static void send_reply(void *socket_to_parent, zmq_msg_t *sender, const char *reply)
{
    const void *sender_data = zmq_msg_data(sender);
    size_t sender_size = zmq_msg_size(sender);

    if (zmq_send(socket_to_parent, sender_data, sender_size, ZMQ_SNDMORE) == -1 || zmq_send(socket_to_parent, reply, strlen(reply), 0) == -1)
    {
        perror("zmq_send");
    }
}




static void handle_exec(void *socket_to_parent, zmq_msg_t *sender, const char *body, size_t body_size)
{
    const char *separator = memchr(body, '\n', body_size);
    if (separator == NULL)
    {
        send_reply(socket_to_parent, sender, "Error: Invalid search request");
        return;
    }

    size_t text_size = (size_t)(separator - body);
    const char *pattern = separator + 1;
    size_t pattern_size = body_size - text_size - 1;

    char *result = build_search_result(body, text_size, pattern, pattern_size);
    if (result == NULL)
    {
        send_reply(socket_to_parent, sender, "Error: Could not build search result");
        return;
    }

    send_reply(socket_to_parent, sender, result);
    free(result);
}



static int send_exec_request(void *socket_to_worker, const char *text, const char *pattern)
{
    const char prefix[] = "EXEC\n";
    size_t prefix_size = sizeof(prefix) - 1;
    size_t text_size = strcspn(text, "\r\n");
    size_t pattern_size = strcspn(pattern, "\r\n");
    size_t request_size = prefix_size + text_size + 1 + pattern_size;

    char *request = malloc(request_size);
    if (request == NULL)
    {
        return 0;
    }

    memcpy(request, prefix, prefix_size);
    memcpy(request + prefix_size, text, text_size);
    request[prefix_size + text_size] = '\n';
    memcpy(request + prefix_size + text_size + 1, pattern, pattern_size);

    int sent = zmq_send(socket_to_worker, request, request_size, ZMQ_DONTWAIT);
    free(request);

    return sent != -1;
}

static void handle_exec_command(void *socket_to_root, int root_id, int id)
{
    char *text = NULL;
    char *pattern = NULL;
    size_t text_capacity = 0;
    size_t pattern_capacity = 0;

    if (getline(&text, &text_capacity, stdin) == -1 || getline(&pattern, &pattern_capacity, stdin) == -1)
    {
        free(text);
        free(pattern);
        return;
    }

    if (socket_to_root == NULL || id != root_id)
    {
        printf("Error:%d: Not found\n", id);
    }
    else if (!send_exec_request(socket_to_root, text, pattern))
    {
        printf("Error:%d: Could not send request\n", id);
    }

    free(text);
    free(pattern);
}


int main(int argc, char *argv[])
{
    if (argc != 2)
    {
        fprintf(stderr, "Usage: %s <id>\n", argv[0]);
        return 1;
    }

    char *end;
    errno = 0;
    long id = strtol(argv[1], &end, 10);

    if (end == argv[1] || *end != '\0' || errno == ERANGE || id < INT_MIN || id > INT_MAX)
    {
        fprintf(stderr, "Invalid node ID: %s\n", argv[1]);
        return 1;
    }

    char endpoint[64];
	snprintf(endpoint, sizeof(endpoint), "ipc:///tmp/oslab-worker-%ld.sock", (long)getpid());

	void *context = zmq_ctx_new();
	if (context == NULL)
	{
		perror("zmq_ctx_new");
		return 1;
	}

	void *socket_to_parent = zmq_socket(context, ZMQ_ROUTER);
	if (socket_to_parent == NULL)
	{
		perror("zmq_socket");
		zmq_ctx_term(context);
		return 1;
	}

	if (zmq_bind(socket_to_parent, endpoint) == -1)
	{
		perror("zmq_bind");
		zmq_close(socket_to_parent);
		zmq_ctx_term(context);
		return 1;
	}

	while (1)
	{
		zmq_msg_t sender;
		zmq_msg_t request;
		zmq_msg_init(&sender);
		zmq_msg_init(&request);

		if (zmq_msg_recv(&sender, socket_to_parent, 0) == -1 || zmq_msg_recv(&request, socket_to_parent, 0) == -1)
		{
			perror("zmq_msg_recv");
			zmq_msg_close(&request);
			zmq_msg_close(&sender);
			break;
		}

		const char *request_data = zmq_msg_data(&request);
		size_t request_size = zmq_msg_size(&request);

		if (request_size == 4 && memcmp(request_data, "PING", 4) == 0)
		{
			send_reply(socket_to_parent, &sender, "PONG");
		}
		else if (request_size >= 5 && memcmp(request_data, "EXEC\n", 5) == 0)
		{
			handle_exec(socket_to_parent, &sender, request_data + 5, request_size - 5);
		}

		zmq_msg_close(&request);
		zmq_msg_close(&sender);
	}

	zmq_close(socket_to_parent);
	zmq_ctx_term(context);

    return 0;
}