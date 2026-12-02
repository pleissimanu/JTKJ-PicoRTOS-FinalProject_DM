#include <stdio.h>
#include <string.h>

#include <pico/stdlib.h>

#include <FreeRTOS.h>
#include <task.h>

#include "tkjhat/sdk.h"
#include "translatemorse.h"

// --- Markus Pirttisalo & Daniel Sarlund ---
// Default stack size for the tasks. It can be reduced to 1024 if task is not using a lot of memory
#define DEFAULT_STACK_SIZE 2048 
// Buffer size for sending morse data to serial client
#define OUTPUT_BUFFER_SIZE 128 
// Buffer size for receiving morse data from serial client. (Relatively small size here so that the message fits onto OLED-display)
#define INPUT_BUFFER_SIZE 35

// Program states. IMU_task and receive_task run continuously on IDLE
enum state { IDLE=1, BUTTON1_PRESSED, BUTTON2_PRESSED, MORSE_READY};
volatile enum state programState = IDLE;

// Character buffer for the current IMU position
static char ch;
// Character array for the received data from Serial Client
static char line[INPUT_BUFFER_SIZE];

// IMU-sensor task
static void IMU_task(void *pvParameters) {
    (void)pvParameters;
    float ax, ay, az, gx, gy, gz, t;
    
    // Read sensor data when IDLE and change value of ch depending on the tilting of the device's x-axis
    // (Device must be kept still to avoid sudden jerks while typing morse)
    while (1) {
        if (programState == IDLE) {
            if (ICM42670_read_sensor_data(&ax, &ay, &az, &gx, &gy, &gz, &t) == 0) {
                if (ax >= 0.7f) { // Tilt to the right
                    ch = ' ';
                }
                else if (ax < -0.7f) { // Tilt to the left
                    ch = '-';
                }
                else { // Center
                    ch = '.';
                }
            }
            else {
                printf("Failed to read imu data\n");
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

// Interrupt handler for the buttons. Changes programState according to button presses when IDLE
static void btn_fxn(uint gpio, uint32_t eventMask) {
    (void)eventMask;
    static uint32_t last_press_ms = 0;

    if (programState == IDLE) {
        uint32_t now_ms = to_ms_since_boot(get_absolute_time());
        if ((now_ms - last_press_ms) < 200) return; // Debounce
        last_press_ms = now_ms;
        if (gpio  == BUTTON1) { 
            programState = BUTTON1_PRESSED;
        }
        else if (gpio == BUTTON2) {
            programState = BUTTON2_PRESSED;
        }
    }
}

// Task for updating and sending the morse string to serial client when buttons are pressed
static void print_task(void *arg){
    (void)arg;
    static char text[OUTPUT_BUFFER_SIZE];
    static int i = 0;
    
    while(1){
        // Button 1 updates char array
        if (programState == BUTTON1_PRESSED) {
            if (i < (OUTPUT_BUFFER_SIZE - 1)) { // To prevent overflow
                if (ch == '.') {
                    toggle_led();
                    buzzer_play_tone(700, 100);
                    toggle_led();
                }
                else if (ch == '-') {
                    toggle_led();
                    buzzer_play_tone(800, 300);
                    toggle_led();
                }
                else if (ch == ' ') {
                    buzzer_play_tone(1000, 50);
                    blink_led(2);
                }
                text[i++] = ch; 
            }
            programState = IDLE;
        }
        // Button 2 terminates morse string and prints it in terminal
        else if (programState == BUTTON2_PRESSED) {
            if (i > 0) {
                text[i] = '\0';
                printf("%s  \n", text);
                i = 0;
                buzzer_play_tone(500, 50);
                buzzer_play_tone(600, 50);
            }
            programState = IDLE;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

// Task for polling and handling the received morse string from USB serial and handing it to displaybuzzer_task. Runs when IDLE
// (Works accordingly only with Serial Client with morse functionality)
static void receive_task(void *arg){
    (void)arg;
    size_t index = 0;

    while (1) {
        if (programState == IDLE) {
            int c = getchar_timeout_us(8000); // Take one char per time and store it in line array, until received the \n
            if (c != PICO_ERROR_TIMEOUT) { // I have received a character
                if (c == '\r') continue; // Ignore CR, wait for LF
                if (c == '\n') {
                    // Terminate and process the collected line
                    line[index] = '\0'; 
                    index = 0;
                    programState = MORSE_READY; // Change programState to MORSE_READY for the displaybuzzer_task
                }
                else if (index < INPUT_BUFFER_SIZE - 1) { 
                    if (c == ' ' && index == 0) { // Ignores leading spaces
                        continue; 
                    }
                    if ((c == ' ') && (index >= INPUT_BUFFER_SIZE - 7)) { // Splits morse string at the end of a letter/word if index approaches INPUT_BUFFER_SIZE
                        line[index] = '\0';
                        index = 0;
                        programState = MORSE_READY;
                        while (programState != IDLE) { // Lets displaybuzzer_task do its thing before continuing reading the received morse string
                            vTaskDelay(pdMS_TO_TICKS(50));
                        }
                        continue;
                    }
                    line[index++] = (char)c; // Updates line array with current char
                    continue;
                }
            }
            else {
                vTaskDelay(pdMS_TO_TICKS(100)); // Wait for new message
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100)); // Wait for other tasks
    }
}

// Task for buzzing and displaying the received morse message from Serial Client. Runs when programState is MORSE_READY
static void displaybuzzer_task(void *arg) {
    (void)arg;
    int dit = 100; // The basic morse unit in milliseconds

    while(1) {
        if (programState == MORSE_READY) {
            clear_display();
            display_morse(line, sizeof(line)); // Function for decoding and displaying received morse from serial client. (From translatemorse.h)

            // Loop for buzzing and blinking the received string in morse
            for (int i = 0; line[i] != '\0'; i++) {
                if (line[i] == '.') {
                    toggle_led();
                    buzzer_play_tone(700, dit);
                    toggle_led();
                    vTaskDelay(pdMS_TO_TICKS(dit)); // A dit
                }
                else if (line[i] == '-') {
                    toggle_led();
                    buzzer_play_tone(800, (dit * 3)); // A dah is 3 times longer than a dit
                    toggle_led();
                    vTaskDelay(pdMS_TO_TICKS(dit));
                }
                else if ((line[i] == ' ') && (line[i + 1] == ' ')) {
                    vTaskDelay(pdMS_TO_TICKS(dit * 6)); // Pauses between words are 7 units
                }
                else if (line[i] == ' ') {
                    vTaskDelay(pdMS_TO_TICKS(dit * 2)); // Pauses between letters are 3 units
                }

            }
            programState = IDLE; // Go back to IDLE when the process is complete
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

int main() {
    stdio_init_all();
    init_hat_sdk();
    sleep_ms(300); // Wait some time so initialization of hat is done
    init_button1();
    init_button2();
    init_buzzer();
    init_display();
    init_led();

    clear_display();
    write_text("iMorse 1.0"); // Welcome user with message on OLED-screen

    while (!stdio_usb_connected()) { // Wait for USB Serial Client
        sleep_ms(10);
    }

    // Setting up the IMU sensor
    if (init_ICM42670() == 0) {
        printf("ICM-42670P initialized successfully!\n");
        if (ICM42670_start_with_default_values() != 0) {
            printf("ICM-42670P could not initialize accelerometer or gyroscope");
        }
    } else {
        printf("Failed to initialize ICM-42670P.\n");
    }

    // Welcome messages
    printf(
        "Welcome to iMorse v1.0!\n"
        "Press Button 1 to type morse and Button 2 to send it.\n"
        "Valid messages typed into Serial Client\n"
        "are beeped in morse and displayed on OLED"
    );

    printf("  \n"); // Dummy "flush" print for Serial Client

    // Interrupt handlers for buttons 1 and 2 
    gpio_set_irq_enabled_with_callback(BUTTON1, GPIO_IRQ_EDGE_FALL, true, btn_fxn);
    gpio_set_irq_enabled(BUTTON2, GPIO_IRQ_EDGE_FALL, true);

    TaskHandle_t hImuTask, hPrintTask, hReceiveTask, hDisplayBuzzerTask = NULL;

    // Create the tasks with xTaskCreate
    BaseType_t result = xTaskCreate(
                IMU_task,     
                "IMUtask",              
                DEFAULT_STACK_SIZE, 
                NULL,               
                2,                  
                &hImuTask);    

    BaseType_t result2 = xTaskCreate(
                print_task,
                "print_task",              
                DEFAULT_STACK_SIZE,   
                NULL,                 
                2,                    
                &hPrintTask);         

    BaseType_t result3 = xTaskCreate(
                displaybuzzer_task, 
                "displaybuzzer",                   
                1024,                   
                NULL,                   
                2,                      
                &hDisplayBuzzerTask);         

    BaseType_t result4 = xTaskCreate(
                receive_task,
                "receive_task",             
                DEFAULT_STACK_SIZE,   
                NULL,                 
                2,                    
                &hReceiveTask);         
    
    // If failed to create tasks
    if(result != pdPASS) {
        printf("IMU task creation failed!\n");
        return 0;
    }
    else if (result2 != pdPASS) {
        printf("print task creation failed!\n");
        return 0;
    }
    else if (result3 != pdPASS) {
        printf("displaybuzzer task creation failed!\n");
        return 0;
    }
    else if (result4 != pdPASS) {
        printf("receive task creation failed!\n");
        return 0;
    }

    // Start the scheduler
    vTaskStartScheduler();

    // Never reach this line
    return 0;
}