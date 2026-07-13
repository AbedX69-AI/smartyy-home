Zigbee Quiz
Q1. You have one ESP32-S3 and one ESP32-C6. Which one(s) can run Zigbee and why?

the c6 
Q2. A Zigbee network has 1 coordinator, 3 routers, and 10 end devices. The coordinator loses power permanently. What happens to the network?
idk but i believe everything continues as is since the system was created but it might also stop joining new members 

Q3. You're building a battery-powered door sensor. Which role should it be: Coordinator, Router, or End Device? Why?
end device so it can sleep

Q4. What's the difference between an endpoint and a cluster? Use the apartment analogy or your own example.
idk

Q5. Your device joined a network yesterday. Today it reboots. Does it need to scan for networks again? What mechanism handles this?
no it comes right back to the system it pulls it out of memory 

Q6. You have a temperature reading task running on core 0. The Zigbee stack runs on core 1. You want to update the temperature attribute. Whats the problem and how do you solve it?
idk but i think we cant cuz the thing will loop forever thing 

Q7. This code is in a signal handler when steering fails:
cppesp_zb_scheduler_alarm((esp_zb_callback_t)bdbCommissionCb,
                       ESP_ZB_BDB_MODE_NETWORK_STEERING, 1000);
Why use esp_zb_scheduler_alarm instead of just calling esp_zb_bdb_start_top_level_commissioning directly with a vTaskDelay?

idk
Q8. Zigbee2MQTT sends "turn on" to your light. Trace the path: what function in your code receives this, what information does it contain, and how do you ultimately turn on the GPIO?
idk

Q9. Whats the difference between esp_zb_factory_reset() and just erasing NVS with nvs_flash_erase()?
idk ,tho i believe the erase will keep te connection until the next power shut down 

Q10. Why does the Zigbee stack require a dedicated FreeRTOS task with an infinite loop, while WiFi and BLE don't?
idk