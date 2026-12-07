#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zmq.h>
#include <signal.h>

static void *connect_to_worker(void *context, pid_t pid)
{
    char endpoint[64];
    snprintf(endpoint, sizeof(endpoint), "ipc:///tmp/oslab-worker-%ld.sock", (long)pid);

    void *socket_to_worker = zmq_socket(context, ZMQ_DEALER);
    if (socket_to_worker == NULL)
    {
        perror("zmq_socket");
        return NULL;
    }

    int receive_timeout = 2000;
    int linger = 0;

    if (zmq_setsockopt(socket_to_worker, ZMQ_RCVTIMEO, &receive_timeout, sizeof(receive_timeout)) == -1 || zmq_setsockopt(socket_to_worker, ZMQ_LINGER, &linger, sizeof(linger)) == -1)
    {
        perror("zmq_setsockopt");
        zmq_close(socket_to_worker);
        return NULL;
    }

    if (zmq_connect(socket_to_worker, endpoint) == -1)
    {
        perror("zmq_connect");
        zmq_close(socket_to_worker);
        return NULL;
    }

    return socket_to_worker;
}

static int worker_is_ready(void *socket_to_worker)
{
    if (zmq_send(socket_to_worker, "PING", 4, ZMQ_DONTWAIT) == -1)
    {
        return 0;
    }

    char reply[4];
    int received = zmq_recv(socket_to_worker, reply, sizeof(reply), 0);

    return received == 4 && memcmp(reply, "PONG", 4) == 0;
}




int main(void)
{
    char line[128];
    char command[32];
    int id;

    void *context = zmq_ctx_new();
    if (context == NULL)
    {
        perror("zmq_ctx_new");
        return 1;
    }

    void *socket_to_root = NULL;
    pid_t root_pid = 0;

    while (fgets(line, sizeof(line), stdin) != NULL)
    {
        if (sscanf(line, "%31s %d", command, &id) == 2 && strcmp(command, "create") == 0)
        {
            if (socket_to_root != NULL)
            {
                
                continue;
            }

            pid_t pid = fork();

            if (pid == -1)
            {
                perror("fork");
                continue;
            }

            if (pid == 0)
            {
                char id_text[32];
                snprintf(id_text, sizeof(id_text), "%d", id);
                execl("./worker", "worker", id_text, (char *)NULL);
                perror("execl");
                _exit(1);
            }

            socket_to_root = connect_to_worker(context, pid);
            if (socket_to_root == NULL || !worker_is_ready(socket_to_root))
            {
                if (socket_to_root != NULL)
                {
                    zmq_close(socket_to_root);
                    socket_to_root = NULL;
                }

                kill(pid, SIGTERM);
                waitpid(pid, NULL, 0);
                puts("Error: Could not start worker");
                continue;
            }

            root_pid = pid;
            printf("Ok: %ld\n", (long)pid);
        }
    }

    if (socket_to_root != NULL)
    {
        zmq_close(socket_to_root);
        kill(root_pid, SIGTERM);
        waitpid(root_pid, NULL, 0);
    }

    zmq_ctx_term(context);
    return 0;
}