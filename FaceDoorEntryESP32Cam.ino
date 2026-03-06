#include <ArduinoWebsockets.h>
#include "esp_http_server.h"
#include "esp_timer.h"
#include "esp_camera.h"
#include "SPIFFS.h"
#include "Arduino.h"
#include "fd_forward.h"
#include "fr_forward.h"
#include "fr_flash.h"
#include <WiFi.h>
#include <Preferences.h>

// --- CONFIGURATION RÉSEAU ---
const char* ssid = "MEGA-2.4G-003725";
const char* password = "523e5fdb";

#define ENROLL_CONFIRM_TIMES 5
#define FACE_ID_SAVE_NUMBER 7

#define CAMERA_MODEL_WROVER_KIT
#include "camera_pins.h"

using namespace websockets;
WebsocketsServer socket_server;
Preferences preferences;

// --- VARIABLES GLOBALES ---
camera_fb_t * fb = NULL;
static face_id_name_list st_face_list; 
static dl_matrix3du_t *aligned_face = NULL; 
char current_enroll_name[32] = "Utilisateur";
mtmn_config_t mtmn_config = {0}; 

long current_millis;                     
long last_detected_millis = 0;           
unsigned long door_opened_millis = 0;

// VARIABLES PARAMÉTRABLES DEPUIS LE WEB
long interval = 5000;                    
long recognition_cooldown = 3000;        
unsigned long auto_open_target = 0;      
unsigned long last_recognition_time = 0; 

typedef struct
{
  uint8_t *image;
  box_array_t *net_boxes;
  dl_matrix3d_t *face_id;
} http_img_process_result;

typedef enum {
  START_STREAM,
  START_DETECT,
  SHOW_FACES,
  START_RECOGNITION,
  START_ENROLL,
  ENROLL_COMPLETE,
  DELETE_ALL,
} en_fsm_state;
en_fsm_state g_state = START_STREAM;

// --- CONFIGURATION LED RGB ET RELAIS ---
#define LED_R_PIN 13 
#define LED_G_PIN 14 
#define LED_B_PIN 15 

#define RELAY_PIN 2

void setLedWhite() {
  digitalWrite(LED_R_PIN, HIGH); 
  digitalWrite(LED_G_PIN, LOW);
  digitalWrite(LED_B_PIN, LOW);
}
void setLedOff() {
  digitalWrite(LED_R_PIN, HIGH);
  digitalWrite(LED_G_PIN, HIGH);
  digitalWrite(LED_B_PIN, HIGH);
}
void setLedGreen() {
  digitalWrite(LED_R_PIN, HIGH);
  digitalWrite(LED_G_PIN, LOW);
  digitalWrite(LED_B_PIN, HIGH);
}
void setLedBlue() {
  digitalWrite(LED_R_PIN, HIGH);
  digitalWrite(LED_G_PIN, HIGH);
  digitalWrite(LED_B_PIN, LOW);
}
void setLedRed() {
  digitalWrite(LED_R_PIN, LOW);
  digitalWrite(LED_G_PIN, HIGH);
  digitalWrite(LED_B_PIN, HIGH);
}

// ==========================================
// 1. GESTION DES FICHIERS (SPIFFS)
// ==========================================
static esp_err_t spiffs_handler(httpd_req_t *req) {
    String path = req->uri;
    if (path == "/") path = "/index.html";
    
    if (!SPIFFS.exists(path)) {
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }

    File file = SPIFFS.open(path, "r");
    String contentType = "text/plain";
    if (path.endsWith(".html")) contentType = "text/html";
    else if (path.endsWith(".css")) contentType = "text/css";
    else if (path.endsWith(".js")) contentType = "application/javascript";

    httpd_resp_set_type(req, contentType.c_str());
    
    uint8_t buffer[1024];
    size_t bytesRead;
    while ((bytesRead = file.read(buffer, sizeof(buffer))) > 0) {
        httpd_resp_send_chunk(req, (const char *)buffer, bytesRead);
    }
    file.close();
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}

// ==========================================
// 2. DÉMARRAGE DU SERVEUR WEB
// ==========================================
void startCameraServer() {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    
    httpd_handle_t server = NULL;
    if (httpd_start(&server, &config) == ESP_OK) {
        httpd_uri_t uri_root = { "/", HTTP_GET, spiffs_handler, NULL };
        httpd_uri_t uri_css  = { "/style.css", HTTP_GET, spiffs_handler, NULL };
        httpd_uri_t uri_js   = { "/script.js", HTTP_GET, spiffs_handler, NULL };
        
        httpd_register_uri_handler(server, &uri_root);
        httpd_register_uri_handler(server, &uri_css);
        httpd_register_uri_handler(server, &uri_js);
    }
}

// ==========================================
// 3. LOGIQUE D'INTELLIGENCE ARTIFICIELLE
// ==========================================
static inline int do_enrollment(face_id_name_list *face_list, dl_matrix3d_t *new_id) {
  int left_sample_face = enroll_face_id_to_flash_with_name(face_list, new_id, current_enroll_name);
  return left_sample_face;
}

static esp_err_t send_face_list(WebsocketsClient &client) {
  client.send("delete_faces"); 
  delay(50); 
  
  face_id_node *head = st_face_list.head;
  char add_face[64];
  
  for (int i = 0; i < st_face_list.count; i++) {
    if (strcmp(head->id_name, "_DELETED_") != 0) {
        sprintf(add_face, "listface:%s", head->id_name);
        client.send(add_face); 
        delay(20); 
    }
    head = head->next;
  }
  return ESP_OK; 
}

static esp_err_t delete_all_faces(WebsocketsClient &client) {
  delete_face_all_in_flash_with_name(&st_face_list); 
  
  face_id_node *head = st_face_list.head;
  while (head != NULL) {
    strcpy(head->id_name, "_DELETED_"); 
    head = head->next;
  }
  
  for(int i = 0; i < 2; i++) {
    setLedRed();
    delay(150);
    setLedOff();
    delay(150);
  }
  setLedWhite();
  
  client.send("delete_faces");
  Serial.println("!!! TOUS LES VISAGES SUPPRIMÉS !!!");
  return ESP_OK; 
}

// ==========================================
// 4. GESTION WEBSOCKET & OUVERTURE DE PORTE
// ==========================================
void open_door(WebsocketsClient &client, String person_name = "") {
  setLedGreen();
  
  digitalWrite(RELAY_PIN, HIGH); 
  
  if(person_name.length() > 0) {
    client.send("door_open:" + person_name);
  } else {
    client.send("door_open"); 
  }
  
  door_opened_millis = millis(); 
}

void handle_message(WebsocketsClient &client, WebsocketsMessage msg) {
  String data = msg.data();
  
  if (data == "stream") {
    g_state = START_STREAM;
    client.send("STREAMING");
  }
  else if (data == "detect") {
    g_state = START_DETECT;
    client.send("DETECTING");
  }
  else if (data.startsWith("capture:")) {
    g_state = START_ENROLL;
    String name = data.substring(8);
    strncpy(current_enroll_name, name.c_str(), sizeof(current_enroll_name));
    client.send("CAPTURING");
    Serial.printf("\n[DEBUT ENREGISTREMENT] Garde la pose pour : %s\n", current_enroll_name);
  }
  else if (data == "recognise") {
    g_state = START_RECOGNITION;
    client.send("RECOGNISING");
  }
  else if (data == "open_door") {
    Serial.println("Ouverture manuelle déclenchée depuis l'interface !");
    open_door(client, "Administrateur (Manuel)");
  }
  // --- PARAMÈTRES WEB ET HISTORIQUE ---
  else if (data.startsWith("set_duration:")) {
    interval = data.substring(13).toInt() * 1000;
    preferences.putUInt("interval", interval);
    Serial.printf("Nouvelle duree sauvegardee : %ld ms\n", interval);
    client.send("sys_msg:Nouvelle duree d'ouverture : " + String(interval/1000) + " s");
  }
  else if (data.startsWith("set_cooldown:")) {
    recognition_cooldown = data.substring(13).toInt() * 1000;
    preferences.putUInt("cooldown", recognition_cooldown);
    Serial.printf("Nouveau delai anti-spam sauvegarde : %ld ms\n", recognition_cooldown);
    client.send("sys_msg:Nouveau delai anti-spam : " + String(recognition_cooldown/1000) + " s");
  }
  else if (data.startsWith("auto_open_delay:")) {
    long delaySec = data.substring(16).toInt();
    auto_open_target = millis() + (delaySec * 1000);
    Serial.printf("Ouverture automatique programmee dans %ld secondes\n", delaySec);
    client.send("sys_msg:Minuteur programme dans : " + String(delaySec) + " s");
  }
  // ------------------------------------
  else if (data.startsWith("remove:")) {
    String personStr = data.substring(7);
    char person[ENROLL_NAME_LEN * FACE_ID_SAVE_NUMBER];
    personStr.toCharArray(person, sizeof(person));
    
    delete_face_id_in_flash_with_name(&st_face_list, person);
    
    face_id_node *head = st_face_list.head;
    while (head != NULL) {
      if (strcmp(head->id_name, person) == 0) {
        strcpy(head->id_name, "_DELETED_"); 
        Serial.printf("Visage supprimé : %s\n", person);
      }
      head = head->next;
    }

    for(int i = 0; i < 2; i++) {
      setLedRed();
      delay(150);
      setLedOff();
      delay(150);
    }
    setLedWhite();

    send_face_list(client); 
  }
  else if (data == "delete_all") {
    delete_all_faces(client);
  }
}

// ==========================================
// 5. SETUP
// ==========================================
void setup() {
    Serial.begin(115200);
    
    preferences.begin("l0k3d-config", false); 
    interval = preferences.getUInt("interval", 5000); 
    recognition_cooldown = preferences.getUInt("cooldown", 3000); 
    Serial.printf("Memoire chargee : Porte=%ld ms, Anti-spam=%ld ms\n", interval, recognition_cooldown);

    pinMode(LED_R_PIN, OUTPUT);
    pinMode(LED_G_PIN, OUTPUT);
    pinMode(LED_B_PIN, OUTPUT);
    setLedWhite(); 

    pinMode(RELAY_PIN, OUTPUT);
    digitalWrite(RELAY_PIN, LOW); 

    if (!SPIFFS.begin(true)) {
        Serial.println("ERREUR : Impossible de monter SPIFFS !");
        return;
    }

    mtmn_config.type = FAST;
    mtmn_config.min_face = 80;
    mtmn_config.pyramid = 0.707;
    mtmn_config.pyramid_times = 4;
    mtmn_config.p_threshold.score = 0.6;
    mtmn_config.p_threshold.nms = 0.7;
    mtmn_config.p_threshold.candidate_number = 20;
    mtmn_config.r_threshold.score = 0.7;
    mtmn_config.r_threshold.nms = 0.7;
    mtmn_config.r_threshold.candidate_number = 10;
    mtmn_config.o_threshold.score = 0.7;
    mtmn_config.o_threshold.nms = 0.7;
    mtmn_config.o_threshold.candidate_number = 1;

    camera_config_t config;
    config.ledc_channel = LEDC_CHANNEL_0;
    config.ledc_timer = LEDC_TIMER_0;
    config.pin_d0 = Y2_GPIO_NUM; config.pin_d1 = Y3_GPIO_NUM; config.pin_d2 = Y4_GPIO_NUM;
    config.pin_d3 = Y5_GPIO_NUM; config.pin_d4 = Y6_GPIO_NUM; config.pin_d5 = Y7_GPIO_NUM;
    config.pin_d6 = Y8_GPIO_NUM; config.pin_d7 = Y9_GPIO_NUM; config.pin_xclk = XCLK_GPIO_NUM;
    config.pin_pclk = PCLK_GPIO_NUM; config.pin_vsync = VSYNC_GPIO_NUM; config.pin_href = HREF_GPIO_NUM;
    config.pin_sscb_sda = SIOD_GPIO_NUM; config.pin_sscb_scl = SIOC_GPIO_NUM; config.pin_pwdn = PWDN_GPIO_NUM;
    config.pin_reset = RESET_GPIO_NUM; config.xclk_freq_hz = 20000000; config.pixel_format = PIXFORMAT_JPEG;

    if (psramFound()) {
        config.frame_size = FRAMESIZE_UXGA; 
        config.jpeg_quality = 15; 
        config.fb_count = 2;
    } else {
        config.frame_size = FRAMESIZE_SVGA; 
        config.jpeg_quality = 15; 
        config.fb_count = 1;
    }

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) {
        Serial.printf("Erreur init caméra 0x%x", err);
        return;
    }

    sensor_t * s = esp_camera_sensor_get();
    s->set_framesize(s, FRAMESIZE_QVGA); 

    Serial.println("Connexion au routeur Wi-Fi...");
    WiFi.begin(ssid, password);
    while (WiFi.status() != WL_CONNECTED) {
        delay(500);
        Serial.print(".");
    }
    Serial.println("");
    Serial.println("Wi-Fi connecté !");
    Serial.print("IP Interface : http://"); 
    Serial.println(WiFi.localIP());

    startCameraServer();
    socket_server.listen(82);

    face_id_name_init(&st_face_list, FACE_ID_SAVE_NUMBER, ENROLL_CONFIRM_TIMES);
    aligned_face = dl_matrix3du_alloc(1, FACE_WIDTH, FACE_HEIGHT, 3); 
    read_face_id_from_flash_with_name(&st_face_list);
}

// ==========================================
// 6. LOOP PRINCIPALE
// ==========================================
void loop() {
  auto client = socket_server.accept();
  client.onMessage(handle_message);
  
  dl_matrix3du_t *image_matrix = dl_matrix3du_alloc(1, 320, 240, 3);
  http_img_process_result out_res = {0};
  out_res.image = image_matrix->item;

  send_face_list(client);
  client.send("STREAMING");

  while (client.available()) {
    client.poll();

    if (auto_open_target > 0 && millis() > auto_open_target) {
        auto_open_target = 0; 
        Serial.println("Déclenchement du minuteur automatique !");
        client.send("sys_msg:Déclenchement du minuteur auto"); 
        open_door(client, "Minuteur Auto");
    }

    if (door_opened_millis > 0 && (millis() - interval > door_opened_millis)) { 
      setLedWhite(); 
      digitalWrite(RELAY_PIN, LOW);
      door_opened_millis = 0; 
    }

    fb = esp_camera_fb_get();
    if (!fb) continue;

    if (g_state == START_DETECT || g_state == START_ENROLL || g_state == START_RECOGNITION)
    {
      out_res.net_boxes = NULL;
      out_res.face_id = NULL;

      fmt2rgb888(fb->buf, fb->len, fb->format, out_res.image);
      out_res.net_boxes = face_detect(image_matrix, &mtmn_config);

      if (out_res.net_boxes)
      {
        if (align_face(out_res.net_boxes, image_matrix, aligned_face) == ESP_OK)
        {
          out_res.face_id = get_face_id(aligned_face);
          last_detected_millis = millis();
          if (g_state == START_DETECT) {
            client.send("FACE DETECTED");
          }

          if (g_state == START_ENROLL)
          {
            int left_sample_face = do_enrollment(&st_face_list, out_res.face_id);
            char enrolling_message[64];

            if (left_sample_face > 0) {
                sprintf(enrolling_message, "SAMPLE NUMBER %d FOR %s", ENROLL_CONFIRM_TIMES - left_sample_face, current_enroll_name);
                client.send(enrolling_message);
                Serial.printf("Photo %d sur 5...\n", ENROLL_CONFIRM_TIMES - left_sample_face);
                
                setLedBlue();
                delay(100);
                setLedWhite(); 
            }
            
            if (left_sample_face <= 0)
            {
              Serial.println("\n[SUCCÈS] Visage capturé !");
              
              for(int i = 0; i < 3; i++) {
                setLedBlue();
                delay(100);
                setLedOff();
                delay(100);
              }
              setLedWhite(); 
              
              g_state = START_STREAM;
              char captured_message[64];
              sprintf(captured_message, "FACE CAPTURED FOR %s", st_face_list.tail->id_name);
              client.send(captured_message);
              
              delay(100); 
              send_face_list(client); 
            }
          }

          if (g_state == START_RECOGNITION  && (st_face_list.count > 0))
          {
            face_id_node *f = recognize_face_with_name(&st_face_list, out_res.face_id);
            
            if (f && strcmp(f->id_name, "_DELETED_") != 0)
            {
              if (millis() - last_recognition_time > recognition_cooldown) {
                  last_recognition_time = millis(); 
                  
                  char recognised_message[64];
                  sprintf(recognised_message, "DOOR OPEN FOR %s", f->id_name);
                  Serial.printf("Personne reconnue : %s\n", f->id_name);
                  
                  open_door(client, String(f->id_name)); 
                  
                  client.send(recognised_message);
              }
            }
            else
            {
              client.send("FACE NOT RECOGNISED");
            }
          }
          dl_matrix3d_free(out_res.face_id);
        }
      }
      else
      {
        if (g_state != START_DETECT) {
          client.send("NO FACE DETECTED");
        }
      }

      if (g_state == START_DETECT && millis() - last_detected_millis > 500) { 
        client.send("DETECTING");
      }
    }

    client.sendBinary((const char *)fb->buf, fb->len);
    esp_camera_fb_return(fb);
    fb = NULL;
  }
  
  dl_matrix3du_free(image_matrix);
}
