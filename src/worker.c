#include "protocol.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct Worker
{
    void *context;
    pid_t controller_pid;
} Worker;

static int find_positions(FILE *output, const char *text, size_t text_size, const char *pattern, size_t pattern_size)
{
    int found = 0;
    if (pattern_size > 0 && pattern_size <= text_size)
    {
        for (size_t position = 0; position <= text_size - pattern_size; position++)
        {
            size_t i;
            for (i = 0; i < pattern_size; i++)
            {
                if (text[position + i] != pattern[i])
                {
                    break;
                }
            }

            if (i == pattern_size)
            {
                if (found && fputc(';', output) == EOF)
                {
                    return 0;
                }
                if (fprintf(output, "%zu", position) < 0)
                {
                    return 0;
                }
                found = 1;
            }
        }
    }

    return found || fputs("-1", output) != EOF;
}

static void reply(Worker *worker, Message message, MessageType type, const char *data, size_t size)
{
    message.type = type;
    message.step--;
    send_message(worker->context, worker->controller_pid, &message, data, size, NULL, 0);
}

static void search(Worker *worker, Message message, const char *data, size_t size)
{
    char *result = NULL;
    size_t result_size = 0;
    FILE *output = open_memstream(&result, &result_size);
    int ok = 0;

    if (output != NULL)
    {
        ok = find_positions(output, data, message.text_size, data + message.text_size, size - message.text_size);
        if (fclose(output) == EOF)
        {
            ok = 0;
        }
    }

    if (ok)
    {
        reply(worker, message, RESULT, result, result_size);
    }
    else
    {
        const char error[] = "Could not build search result";
        reply(worker, message, SEARCH_ERROR, error, sizeof(error) - 1);
    }
    free(result);
}

static void *search_loop(void *arg)
{
    Worker *worker = arg;
    void *queue = zmq_socket(worker->context, ZMQ_PULL);
    if (queue == NULL || zmq_connect(queue, "inproc://search") == -1)
    {
        exit(1);
    }

    zmq_msg_t frame;
    zmq_msg_init(&frame);
    while (zmq_msg_recv(&frame, queue, 0) != -1)
    {
        Message message;
        if (read_message(&frame, &message))
        {
            const char *data = zmq_msg_data(&frame);
            search(worker, message, data + sizeof(message), zmq_msg_size(&frame) - sizeof(message));
        }
    }

    zmq_msg_close(&frame);
    zmq_close(queue);
    return NULL;
}

static void handle_message(Worker *worker, void *queue, zmq_msg_t *frame)
{
    Message message;
    if (!read_message(frame, &message) || message.step == 0 || message.path[message.step] != getpid())
    {
        return;
    }

    const char *data = (const char *)zmq_msg_data(frame) + sizeof(message);
    size_t size = zmq_msg_size(frame) - sizeof(message);

    if (message.type == PONG || message.type == RESULT || message.type == SEARCH_ERROR)
    {
        message.step--;
        send_message(worker->context, worker->controller_pid, &message, data, size, NULL, 0);
    }
    else if (message.step + 1 < message.path_size)
    {
        Message next = message;
        next.step++;
        if (!send_message(worker->context, worker->controller_pid, &next, data, size, NULL, 0) && message.type == SEARCH)
        {
            const char error[] = "Node is unavailable";
            reply(worker, message, SEARCH_ERROR, error, sizeof(error) - 1);
        }
    }
    else if (message.type == PING)
    {
        reply(worker, message, PONG, NULL, 0);
    }
    else if (message.type == SEARCH && message.text_size <= size)
    {
        if (zmq_msg_send(frame, queue, ZMQ_DONTWAIT) == -1)
        {
            const char error[] = "Search queue is full";
            reply(worker, message, SEARCH_ERROR, error, sizeof(error) - 1);
        }
    }
}

int main(int argc, char **argv)
{
    if (argc != 2)
    {
        return 1;
    }

    Worker worker;
    worker.controller_pid = (pid_t)strtol(argv[1], NULL, 10);
    worker.context = zmq_ctx_new();
    if (worker.context == NULL)
    {
        return 1;
    }

    void *inbox = open_inbox(worker.context, worker.controller_pid, getpid());
    void *queue = zmq_socket(worker.context, ZMQ_PUSH);
    if (inbox == NULL || queue == NULL || zmq_bind(queue, "inproc://search") == -1)
    {
        return 1;
    }

    pthread_t thread;
    if (pthread_create(&thread, NULL, search_loop, &worker) != 0)
    {
        return 1;
    }

    zmq_msg_t frame;
    zmq_msg_init(&frame);
    while (zmq_msg_recv(&frame, inbox, 0) != -1)
    {
        handle_message(&worker, queue, &frame);
    }

    zmq_ctx_shutdown(worker.context);
    pthread_join(thread, NULL);
    zmq_msg_close(&frame);
    zmq_close(queue);
    zmq_close(inbox);
    zmq_ctx_term(worker.context);
    return 0;
}
