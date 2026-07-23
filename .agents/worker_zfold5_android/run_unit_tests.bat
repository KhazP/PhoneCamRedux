@echo off
set JUNIT=C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_zfold5_android\libs\junit-4.13.2.jar
set HAMCREST=C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_zfold5_android\libs\hamcrest-core-1.3.jar
set ANDROID=C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_zfold5_android\libs\android.jar
set STDLIB=C:\Program Files\Android\Android Studio\plugins\Kotlin\kotlinc\lib\kotlin-stdlib.jar
set KOTLIN_COMPILER=C:\Program Files\Android\Android Studio\plugins\Kotlin\kotlinc\lib\kotlin-compiler.jar
set OUT=C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_zfold5_android\build_test
set STUBS_DIR=C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_zfold5_android\stubs

if not exist "%OUT%" mkdir "%OUT%"

javac -d "%OUT%" "%STUBS_DIR%\android\os\Build.java" "%STUBS_DIR%\android\util\Log.java"
if %ERRORLEVEL% NEQ 0 (
    echo Java stubs compilation failed!
    exit /b %ERRORLEVEL%
)

java -jar "%KOTLIN_COMPILER%" "@C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_zfold5_android\args.txt"
if %ERRORLEVEL% NEQ 0 (
    echo Kotlin compilation failed!
    exit /b %ERRORLEVEL%
)

java -cp "%OUT%;%JUNIT%;%HAMCREST%;%ANDROID%;%STDLIB%" org.junit.runner.JUnitCore com.phonecam.stream4k.CapabilityProbeTest com.phonecam.stream4k.HevcFormatDetectorTest com.phonecam.stream4k.JsonHelperTest com.phonecam.stream4k.RtpHevcPacketizerTest com.phonecam.stream4k.Stream4kControllerTest com.phonecam.stream4k.UdpStreamSenderTest
