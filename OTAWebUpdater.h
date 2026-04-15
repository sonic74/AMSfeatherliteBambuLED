// modified from
// https://github.com/espressif/arduino-esp32/blob/master/libraries/ArduinoOTA/examples/OTAWebUpdater/OTAWebUpdater.ino

#include <WebServer.h>
#include <Update.h>

WebServer server(80);
extern char ams_filament_setting_json[1024];
extern char progress_json[256];

/*
 * Server Index Page
 */
 
const char* serverIndex = R"(

<html>
<head>
<title>AMS SL</title>
<link rel="icon" href="https://www.m5stack.com/assets/favicon.ico">
<script src='https://ajax.googleapis.com/ajax/libs/jquery/3.2.1/jquery.min.js'></script>
</head>
<body>
<form method='POST' action='#' enctype='multipart/form-data' id='upload_form'>
  <input type='file' name='update' accept='.ino.bin'> <input type='submit' value='Update'>
</form>
<div id='prg'><!--progress: 0%--></div>

<p><tt><a href="ams_filament_setting.json">ams_filament_setting</a></tt>:<br><textarea id='datentransfer_ams_filament_setting' cols='50' rows='21'></textarea>
<p><tt><a href="progress.json">progress</a></tt>:<br><textarea id='datentransfer_progress' cols='50' rows='14'></textarea>
<script>
function transfer(url) {
	console.log('transfer('+url);
	var xmlhttp = new XMLHttpRequest();
	xmlhttp.onreadystatechange = function() {
		if (xmlhttp.readyState == XMLHttpRequest.DONE) {
			console.log(xmlhttp.response)
			$("#datentransfer_"+url).val(xmlhttp.response)
		}
	}
	xmlhttp.open('GET', url+'.json');
	xmlhttp.send(null);
}
transfer('ams_filament_setting')
transfer('progress')

$('form').submit(function(e){
  e.preventDefault();
  var form = $('#upload_form')[0];
  var data = new FormData(form);
  $.ajax({
    url: '/update',
    type: 'POST',
    data: data,
    contentType: false,
    processData: false,
    xhr: function() {
      var xhr = new window.XMLHttpRequest();
      xhr.upload.addEventListener('progress', function(evt) {
        if (evt.lengthComputable) {
          var per = evt.loaded / evt.total;
          $('#prg').html('progress: ' + Math.round(per*100) + '%');
        }
      }, false);
      return xhr;
    },
    success: function(d, s) {
      console.log('success!') 
    },
    error: function (a, b, c) {
      console.log('error!') 
    }
  });
});
</script>
</body>
</html>

)";

/*
 * setup function
 */
void setup_OTAWebUpdater(void) {
  /*return index page which is stored in serverIndex */
  server.on("/", HTTP_GET, []() {
    server.sendHeader("Connection", "close");
    server.send(200, "text/html", /*loginIndex*/serverIndex);
  });
  server.on("/ams_filament_setting.json", HTTP_GET, []() {
    server.sendHeader("Connection", "close");
    server.send(200, "application/json", ams_filament_setting_json);
  });
  server.on("/progress.json", HTTP_GET, []() {
    server.sendHeader("Connection", "close");
    server.send(200, "application/json", progress_json);
  });
  /*handling uploading firmware file */
  server.on("/update", HTTP_POST, []() {
    server.sendHeader("Connection", "close");
    server.send(200, "text/plain", (Update.hasError()) ? "FAIL" : "OK");
    ESP.restart();
  }, []() {
    HTTPUpload& upload = server.upload();
    if (upload.status == UPLOAD_FILE_START) {
      Serial.printf("Update: %s\n", upload.filename.c_str());
      M5.Lcd.printf("Update: %s\n", upload.filename.c_str());
      if (!Update.begin(UPDATE_SIZE_UNKNOWN)) { //start with max available size
        Update.printError(Serial);
      }
    } else if (upload.status == UPLOAD_FILE_WRITE) {
      /* flashing firmware to ESP*/
      if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
        Update.printError(Serial);
      }
    } else if (upload.status == UPLOAD_FILE_END) {
      if (Update.end(true)) { //true to set the size to the current progress
        Serial.printf("Update Success: %u\nRebooting...\n", upload.totalSize);
        M5.Lcd.printf("Update Success: %u\nRebooting...\n", upload.totalSize);
      } else {
        Update.printError(Serial);
      }
    }
  });
  server.begin();
}

void loop_OTAWebUpdater(void) {
  server.handleClient();
}
