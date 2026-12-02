@echo off
rem Stops the ARROW server and the AI
curl -s -X POST http://localhost:8100/api/shutdown >nul 2>&1 && (echo ARROW stopped.) || (echo ARROW was not running.)
timeout /t 2 >nul
