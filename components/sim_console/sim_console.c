// sim console: lets a test (or me typing) drive fake sensors over serial
// only built in when CONFIG_ZB_SIM_SENSORS is on, which is only for qemu
//
// commands, one per line:
//   beam <dur_ms> [gap_ms]   item passes the beam: break for dur_ms, starting gap_ms after the last edge (default 1000)
//   dist <mm> [mm ...]       queue up readings for the next ultrasonic pings
//   dist none                clear the queue so the next pings time out
// every command answers with "SIM ok ..." or "SIM err ..." so a test knows it landed

#include "sim_console.h"
#include "sdkconfig.h"

#if CONFIG_ZB_SIM_SENSORS

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "fullness_sensor.h"
#include "usage_sensor.h"

// fake clock for beam edges, in us. starts at 10 s so it never looks like boot time
// using my own clock makes the timing exact, so tests don't depend on how fast qemu runs
static int64_t s_sim_t_us = 10 * 1000 * 1000;

static void handle_line(char *line)
{
    char *cmd = strtok(line, " ");
    if (cmd == NULL)
    {
        return;
    }

    if (strcmp(cmd, "beam") == 0)
    {
        char *a = strtok(NULL, " ");
        char *b = strtok(NULL, " ");
        if (a == NULL)
        {
            printf("SIM err beam needs <dur_ms>\n");
            return;
        }
        long dur_ms = strtol(a, NULL, 10);
        long gap_ms = b ? strtol(b, NULL, 10) : 1000;

        s_sim_t_us += (int64_t)gap_ms * 1000;
        usage_sensor_sim_edge(true, s_sim_t_us); // beam broken
        s_sim_t_us += (int64_t)dur_ms * 1000;
        usage_sensor_sim_edge(false, s_sim_t_us); // beam back
        printf("SIM ok beam dur=%ld gap=%ld\n", dur_ms, gap_ms);
        return;
    }

    if (strcmp(cmd, "dist") == 0)
    {
        char *tok = strtok(NULL, " ");
        if (tok != NULL && strcmp(tok, "none") == 0)
        {
            fullness_sensor_sim_clear();
            printf("SIM ok dist none\n");
            return;
        }
        int n = 0;
        while (tok != NULL)
        {
            if (fullness_sensor_sim_push_mm((uint32_t)strtoul(tok, NULL, 10)) != ESP_OK)
            {
                printf("SIM err dist queue full\n");
                return;
            }
            n++;
            tok = strtok(NULL, " ");
        }
        printf("SIM ok dist n=%d\n", n);
        return;
    }

    printf("SIM err unknown '%s'\n", cmd);
}

static void sim_console_task(void *arg)
{
    char line[128];
    printf("SIM ready\n");
    while (fgets(line, sizeof line, stdin) != NULL)
    {
        line[strcspn(line, "\r\n")] = '\0';
        handle_line(line);
    }
    vTaskDelete(NULL);
}

void sim_console_start(void)
{
    // the console has no rx driver by default, so install one and point stdin at it
    uart_driver_install(UART_NUM_0, 256, 0, 0, NULL, 0);
    uart_vfs_dev_use_driver(UART_NUM_0);
    setvbuf(stdin, NULL, _IONBF, 0);
    xTaskCreate(sim_console_task, "sim_console", 3072, NULL, 4, NULL);
}

#else

void sim_console_start(void)
{
}

#endif
