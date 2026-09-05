#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "esp_err.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "freertos/semphr.h"
#include "esp_check.h"
#define TM1637_DELAY_US 5 //~200KHz
#define TM1637_MIN_BRIGHTNESS 0
#define TM1637_MAX_BRIGHTNESS 7 // 8 brightness levels corresponding to duty of 1/16 to 14/16
static const char *TAG = "TM1637_DRIVER";
//TM1637 HARDWARE config struct
typedef struct{
    gpio_num_t clk_pin; 
    gpio_num_t dio_pin;
    uint8_t brightness; // initial brightness level
} tm1637_config_t;
/*TM1637 context struct, holds current state of display: FreeRTOS Mutex handle, current brightness level, GPIO pins
struct is private, only its pointer is public to avoid accidental change of its variables (Opaque Pointer)*/
struct tm1637_context_t{
    SemaphoreHandle_t bus_mutex;
    uint8_t current_brightness;
    gpio_num_t clk_pin;
    gpio_num_t dio_pin;
};
//Public Opaque pointer for tm1637_context_t
typedef struct tm1637_context_t* tm1637_handle_t;

//Helpers
static const uint8_t digit_to_hex[]={//Lookup Table array for converting base10 int to display segment mask
    0x3F, //Index 0 Represents the number 0
    0x06, //1
    0x5B, //2
    0x4F, //3
    0x66, //4
    0x6D, //5
    0x7D, //6
    0x07, //7
    0x7F, //8
    0x6f, //9   //To add deciml point, add 128 to hex to flip bit7 (MSB)
    0x00 //OFF used for when 
};
static void tm1637_delay(void){ // this represents half of 100Hz period, 1 period is is clk high, dio set, delay, clk low, delay
    esp_rom_delay_us(TM1637_DELAY_US);
    return;
}
static bool is_gpio_valid(int gpio){
    int valid_gpios[] = {4,13,16,17,18,19,21,22,23,25,26,27,32,33};
    for(int i=0; i<14; i++){
        if(valid_gpios[i] == gpio){
            return true;
        }
    }
    return false;
}

/*Initialisation of TM1637 hardware and driver context
Memory allocated for device context, GPIOs configured as open drain outputs with internal pullups
& Mutex is instantiated (for thread safe operation)*/
esp_err_t tm1637_init(const tm1637_config_t* config, tm1637_handle_t* handle_out){
    esp_err_t err = ESP_OK;
    if(config == NULL){//means that config struct not declared
        err = ESP_ERR_INVALID_ARG; //returns if config struct is uninitialised
        ESP_LOGE(TAG, "tm1637_init failed on: tm1637_config_t pointer is NULL: %s", esp_err_to_name(err));
        return(err);
    }
    else if(!(is_gpio_valid((int)config->clk_pin)) || !(is_gpio_valid((int)config->dio_pin))){//Check if valid GPIOS used
        err = ESP_ERR_INVALID_ARG; //invalid gpios have been passed to config struct
        ESP_LOGE(TAG, "tm1637_init failed on: tm1637_config_t GPIOs Invalid: %s", esp_err_to_name(err));
        return(err);
    }
    else if(handle_out == NULL){//if handle_out NULL then its points to nothing i.e. the handle has not been declared in main
        err = ESP_ERR_INVALID_ARG;
        ESP_LOGE(TAG, "tm1637_init failed on: tm1637_handle_t* arg is NULL, handle may be undeclared? %s", esp_err_to_name(err));
        return(err);
    }
    //Configure Gpios with open drain output and pull up enabled
    gpio_config_t bus_config={
        .pin_bit_mask = (1ULL<<((uint64_t)config->clk_pin)) | (1ULL<<((uint64_t)config->dio_pin)), //config both CLK and DIO
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&bus_config);
    gpio_set_level((config->clk_pin), 1);
    gpio_set_level((config->dio_pin), 1); //Both Lines idle HIGH
    
    //allocate memory for the private device context struct
    *(handle_out) = (struct tm1637_context_t*) malloc(sizeof(struct tm1637_context_t));
    //Check if memory allocation successfull and return if it is not.
    if(*(handle_out)==NULL){
        err = ESP_ERR_NO_MEM;
        ESP_LOGE(TAG, "tm1637_init() failed to allocate memory. Error Code: %s", esp_err_to_name(err));
        return(err);
    }
    //instantiate mutex AFTER memory alloc to avoid mem leaks on failed inits
    SemaphoreHandle_t xBusMutex = xSemaphoreCreateMutex();

    //memory allocation was successful so populate the context struct
    (*(handle_out))->clk_pin = config->clk_pin;
    (*(handle_out))->dio_pin = config->dio_pin;
    (*(handle_out))->current_brightness = config->brightness;
    (*(handle_out))->bus_mutex = xBusMutex;
    err = ESP_OK;
    ESP_LOGI(TAG, "tm1637_init() successful: %s", esp_err_to_name(err));
    return(err);
}

/*Change screen brightness public function
@Params[in] handle TM1637 device handle
            level brightness level 0-7
pulls DIO low while CLK high to START send of display control command frame
8 bit command byte is bit banged, ranging from 0x88 (display off) to 0x8F (max brightness)
Reads Ack signal (DIO LOW) on 9th clock pulse
STOPS by pulling DIO high while CLK is high
*/
esp_err_t tm1637_set_brightness(tm1637_handle_t handle, uint8_t level){
    esp_err_t err;
    if(handle==NULL){
        err = ESP_ERR_INVALID_ARG; //Handle NULL so device context is undefined
        ESP_LOGE(TAG, "_set_brightness FAILED on Device handle NULL undefined device context error: %s", esp_err_to_name(err));
        return(err);
    }
    if((level<TM1637_MIN_BRIGHTNESS) || (level>TM1637_MAX_BRIGHTNESS)){
        err = ESP_ERR_INVALID_ARG; //brightness out of range
        ESP_LOGE(TAG, "_set_brightness FAILED on Brightness out of range: %s", esp_err_to_name(err));
        return(err);
    }
    //Attempt to take Mutex, waiting up to 100ms before returning timeout error to prevent deadlock to prevent deadlock
    BaseType_t xReturn = xSemaphoreTake(handle->bus_mutex, pdMS_TO_TICKS(100));
    if(xReturn==pdFALSE){
        err = ESP_ERR_TIMEOUT;//could not take mutex within 100ms
        ESP_LOGE(TAG, "_set_brightness FAILED on Could not aquire semaphore within time limit: %s", esp_err_to_name(err));
        return(err);
    }
    /*convert 0-7 brightness level to 0x88 to 0x8F command byte to be transmitted*/
    uint8_t u8Byte = 0x88 + level;
    //Mutex acquired, now pull DIO LOW while CLK HIGH to start communication
    if(gpio_get_level(handle->clk_pin)==0){//check if clk low,& reset it to high if it is to allow dio to pull low first
        gpio_set_level(handle->clk_pin, 1);
    }
    gpio_set_level(handle->dio_pin, 0);
    //send bit by bit LSB first, bit extracted by right shift by i and AND mask with 1
    for(int i=0; i<8; i++){
        gpio_set_level(handle->clk_pin, 0);
        gpio_set_level(handle->dio_pin, ((u8Byte >> i)&1));
        tm1637_delay();
        gpio_set_level(handle->clk_pin, 1);
        tm1637_delay();
    }
    /*pull clk low for falling edge of 8th & wait for half cycle 
    then release DIO by setting to one befor pulsing rising edge of 9th then read dio to confirm its low for ACK*/
    gpio_set_level(handle->clk_pin, 0);
    gpio_set_level(handle->dio_pin, 1);
    tm1637_delay();
    gpio_set_level(handle->clk_pin, 1);
    if(gpio_get_level(handle->dio_pin)==1){//failed to ACK
        err = ESP_ERR_TIMEOUT; // no log yet as it is heavy operation, so end communication first
    }
    //falling edge of 9th is when tm1637 releases DIO, wait another negative half then put both lines back to high idle
    tm1637_delay();
    gpio_set_level(handle->clk_pin, 0);
    tm1637_delay();
    gpio_set_level(handle->clk_pin, 1);
    tm1637_delay();
    gpio_set_level(handle->dio_pin, 1);
    //Byte transmission STOP
    if(err==ESP_ERR_TIMEOUT){
        ESP_LOGE(TAG, "_set_brightness FAILED on Slave Failed to ACK. %s", esp_err_to_name(err));
    }
    else{
        ESP_LOGI(TAG, "_set_brightness SUCCESS! %s", esp_err_to_name(err));
    }
    xSemaphoreGive(handle->bus_mutex);
    return(err);
}

/*Writes raw hax data to a specific segment
Params[in]: @ handle TM1637 dev handle
            @ digit_index Target digit position (0-3)
            @hex_val 8bit segment mask to be written
    Transmission sequence
        START
        Data Command Setting Byte to WRITE in Normal, Fixed Addr Mode (0x44)
        ACK, STOP
        START
        Address Command Setting byte, to dictate which Numeral to update(0xC0 - 0xC3)
        ACK
        Data Byte (Segment Mask LSB first (SEG1))
        ACK, STOP
        START
        Display Control Frame to restate currently set brughtness setting
        ACK, STOP
        */
esp_err_t tm1637_set_segment_raw(tm1637_handle_t handle, uint8_t digit_index, uint8_t hex_val){
    esp_err_t err;
    if(digit_index>3){
        err = ESP_ERR_INVALID_ARG;//Attempting to write to OOB digit;
        ESP_LOGE(TAG, "_set_segment_raw FAILED on: Digit Index Out of Bounds: %s", esp_err_to_name(err));
        return(err);
    }
    else if(handle==NULL){
        err = ESP_ERR_INVALID_ARG; //handle is NULL So Context is uninitialised;
        ESP_LOGE(TAG, "_set_segment_raw FAILED on: Handle is NULL, meaning undecalred device context: %s", esp_err_to_name(err));
        return(err);
    }
     //Attempt to take Mutex, waiting up to 100ms before returning timeout error to prevent deadlock to prevent deadlock
    BaseType_t xReturn = xSemaphoreTake(handle->bus_mutex, pdMS_TO_TICKS(100));
    if(xReturn==pdFALSE){
        err = ESP_ERR_TIMEOUT;//could not take mutex within 100ms
        ESP_LOGE(TAG, "_set_brightness FAILED on Could not aquire semaphore within time limit: %s", esp_err_to_name(err));
        return(err);
    }
    uint8_t command_byte = 0x44;// WRITE in NORMAL, FIXED ADDR mode
    uint8_t address_byte = 0xC0 + digit_index; //What Digit of display we are writing to
    //Mutex has been acquired so begin transmission of first byte frame: DAta Command (0x44)
    if(gpio_get_level(handle->clk_pin)==0){//check if clk low,& reset it to high if it is to allow dio to pull low first
        gpio_set_level(handle->clk_pin, 1);
    }
    gpio_set_level(handle->dio_pin, 0); //Pulls DIO low to begin communication
    //send bit by bit LSB first, bit extracted by right shift by i and AND mask with 1
    for(int i=0; i<8; i++){
        gpio_set_level(handle->clk_pin, 0);
        gpio_set_level(handle->dio_pin, ((command_byte >> i)&1));
        tm1637_delay();
        gpio_set_level(handle->clk_pin, 1);
        tm1637_delay();
    }
    /*pull clk low for falling edge of 8th & wait for half cycle 
    then release DIO by setting to one befor pulsing rising edge of 9th then read dio to confirm its low for ACK*/
    gpio_set_level(handle->clk_pin, 0);
    gpio_set_level(handle->dio_pin, 1);//Release control so TM1637 can ACK
    tm1637_delay();
    gpio_set_level(handle->clk_pin, 1);
    if(gpio_get_level(handle->dio_pin)==1){//failed to ACK
        err = ESP_ERR_TIMEOUT; // no log yet as it is heavy operation, so end communication first
    }
    //falling edge of 9th is when tm1637 releases DIO, wait another negative half then put both lines back to high idle
    tm1637_delay();
    gpio_set_level(handle->clk_pin, 0);
    tm1637_delay();
    gpio_set_level(handle->clk_pin, 1);
    tm1637_delay();
    gpio_set_level(handle->dio_pin, 1);
    //Byte transmission STOP
    if(err==ESP_ERR_TIMEOUT){
        ESP_LOGE(TAG, "_set_brightness FAILED on Slave Failed to ACK on WRITE COMMAND  %s", esp_err_to_name(err));
        xSemaphoreGive(handle->bus_mutex);
       return(err);
    }
    //Command Byte sent successfully, now same procedure for ADDR byte
    if(gpio_get_level(handle->clk_pin)==0){//check if clk low,& reset it to high if it is to allow dio to pull low first
        gpio_set_level(handle->clk_pin, 1);
    }
    gpio_set_level(handle->dio_pin, 0);
    //send bit by bit LSB first, bit extracted by right shift by i and AND mask with 1
    for(int i=0; i<8; i++){
        gpio_set_level(handle->clk_pin, 0);
        gpio_set_level(handle->dio_pin, ((address_byte >> i)&1));
        tm1637_delay();
        gpio_set_level(handle->clk_pin, 1);
        tm1637_delay();
    }
    /*pull clk low for falling edge of 8th & wait for half cycle 
    then release DIO by setting to one befor pulsing rising edge of 9th then read dio to confirm its low for ACK*/
    gpio_set_level(handle->clk_pin, 0);
    gpio_set_level(handle->dio_pin, 1);
    tm1637_delay();
    gpio_set_level(handle->clk_pin, 1);
    if(gpio_get_level(handle->dio_pin)==1){//failed to ACK
        err = ESP_ERR_TIMEOUT; // Failed to ACK ADDR Byte so no point carrying on with transmission of Data
        ESP_LOGE(TAG, "_set_segment_raw() FAILED to ACK on ADDR Byte: %s", esp_err_to_name(err));
        xSemaphoreGive(handle->bus_mutex);
        return(err);
    }
    tm1637_delay();
    
//NO STOP & START between ADDR & DATA Frame, only ACK
  
    //send bit by bit LSB first, bit extracted by right shift by i and AND mask with 1
    for(int i=0; i<8; i++){
        gpio_set_level(handle->clk_pin, 0);
        gpio_set_level(handle->dio_pin, ((hex_val >> i)&1));
        tm1637_delay();
        gpio_set_level(handle->clk_pin, 1);
        tm1637_delay();
    }
    /*pull clk low for falling edge of 8th & wait for half cycle 
    then release DIO by setting to one befor pulsing rising edge of 9th then read dio to confirm its low for ACK*/
    gpio_set_level(handle->clk_pin, 0);
    gpio_set_level(handle->dio_pin, 1);
    tm1637_delay();
    gpio_set_level(handle->clk_pin, 1);
    if(gpio_get_level(handle->dio_pin)==1){//failed to ACK
        err = ESP_ERR_TIMEOUT; // no log yet as it is heavy operation, so end communication first
    }
    //falling edge of 9th is when tm1637 releases DIO, wait another negative half then put both lines back to high idle
    tm1637_delay();
    gpio_set_level(handle->clk_pin, 0);
    tm1637_delay();
    gpio_set_level(handle->clk_pin, 1);
    tm1637_delay();
    gpio_set_level(handle->dio_pin, 1);
    //Byte transmission STOP
    if(err==ESP_ERR_TIMEOUT){
        ESP_LOGE(TAG, "_set_brightness FAILED on Slave Failed to ACK on SEGMENT MASK DATA. %s", esp_err_to_name(err));
        xSemaphoreGive(handle->bus_mutex);
        return(err);
    }
    //Segment Mask has been sent successfully, now to transmit the current brightness again 
    //Need to release Mutex before calling _set_brightness() as it will attempt to take it
    xSemaphoreGive(handle->bus_mutex);
    err = tm1637_set_brightness(handle, handle->current_brightness);
    if(err!=ESP_OK){
        ESP_LOGE(TAG, "_set_brightness FAILED INSIDE _set_segment_raw: %s", esp_err_to_name(err));
    }else{
        ESP_LOGI(TAG, "_set_segment_raw SUCCESS: %s", esp_err_to_name(err));
    }
    return(err);
}
/**
 * @brief Render a base-10 integer across the display.
 * 
 * @param[in] handle         TM1637 device handle.
 * @param[in] number         Integer to display (0 to 9999).
 * @param[in] leading_zeroes If true, pads the number with leading zeroes.
 * Uses _set_segment_raw() to write 4 digit number to the 4 digit display,
 Extracts each individual digit from number Param, then converts it to corresponding segment mask,
 then each number is written to display.*/
 esp_err_t tm1637_set_number(tm1637_handle_t handle, uint16_t number, bool leading_zeroes){
     esp_err_t err;
     if(handle==NULL){
        err = ESP_ERR_INVALID_ARG;
        ESP_LOGE(TAG, "_set_number FAILED on HANDLE is NULL, meaning undeclared device context: %s", esp_err_to_name(err));
        return(err);
     }
     if(number>9999){
        err = ESP_ERR_INVALID_ARG;
        ESP_LOGE(TAG, "_set_number FAILED on ARGUMENT OOB, must be in range (0-9999): %s", esp_err_to_name(err));
        return(err);
     }

     //Isolate each individual digit from 0-9999 Number and populate uint8_t arraydepending on whether output is to display leading zeroes
    uint8_t digits[4];
    //populate digits array, with leading zeroes
        for(int i=3;i>=0;i--){//Loop from 3 to 0 to so units is rightmost & thousands is left, mimicing clock display
            digits[i]= number%10; //Extracts rightmost digit
            number/=10; //Shift right one DP
        }

    if(leading_zeroes==false){
        bool flag = false; //Flips to true on first non-zero number so subsequent zeros are displayed
        for(int i=0; i<3; i++){//Loops from 0-2 (Thousands down to Tens) to catch leading zeroes and replace them with digit 10 (0x00 in lookup array)
            if(digits[i]==0 && !flag){
                digits[i] = 10;
            }
            else{
                flag = true;
            }
        }
    }

     //Loop through digits array, sending with _set_segment_raw() on each iteration and reading error return val
     for(int dig_index=0; dig_index<4;dig_index++){
        err = tm1637_set_segment_raw(handle, dig_index, digit_to_hex[digits[dig_index]]);
        if(err!=ESP_OK){
            ESP_LOGE(TAG, "_set_number() FAILED on call of _set_segment_raw() for digit %d, Returned: %s", dig_index, esp_err_to_name(err));
            return(err);
        }
     }
     ESP_LOGI(TAG, "_set_number() SUCCESFULLY CALLED: %s", esp_err_to_name(err));
     return(err);
 }


 //Clears the entire display by sending 0x00 (screen OFF) with _set_segment_raw() to each digit.
 esp_err_t tm1637_clear(tm1637_handle_t handle){
    esp_err_t err;
    if(handle==NULL){
        err = ESP_ERR_INVALID_ARG;
        ESP_LOGE(TAG, "_clear() FAILED on HANDLE is NULL, meaning undeclared device context: %s", esp_err_to_name(err));
        return(err);
    }
    for(int i=0; i<4; i++){//Loop & send 0x00 to each display segment
        err = tm1637_set_segment_raw(handle, i, 0x00);
        if(err!=ESP_OK){
            ESP_LOGE(TAG, "_clear() FAILED on Call of _set_segment_raw() for digit %d Returned: %s", i, esp_err_to_name(err));
            return(err);
        }
    }
    ESP_LOGI(TAG, "_clear() SUCCESFULLY CALLED %s", esp_err_to_name(err));
    return(err);
 }

 //Deinitialises the set up driver and frees system memory, to avoid memory leaks
 //Releases the GPIOs, frees the RTOS Mutex, & frees allocated RAM
 esp_err_t tm1637_deinit(tm1637_handle_t handle){
    esp_err_t err;
    if(handle==NULL){
        err = ESP_ERR_INVALID_ARG;
        ESP_LOGE(TAG, "_deinit() FAILED on HANDLE is NULL, meaning undeclared device context: %s", esp_err_to_name(err));
        return(err);
    }

    //Release DIO & CLK Gpios
    gpio_reset_pin(handle->clk_pin);
    gpio_reset_pin(handle->dio_pin);

    //Delete Mutex 
    vSemaphoreDelete(handle->bus_mutex);
    //Free the block of ram allocated to hold context structure
    free(handle);
    //Set handle pointer to null so application knows this instance of driver no longer exists
    handle = NULL;
    err=ESP_OK;
    ESP_LOGI(TAG, "_deinit() SUCESSFULLY CALLED, Deleted Device Confirmed: %s", esp_err_to_name(err));
    return(err);
 }
