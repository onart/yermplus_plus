@echo off
rem Default image tolerances for one GPU test block, read from tests\suite.tsv
rem (spec-23 TR - the suite is the one place for them):
rem   call "%~dp0_suite_tol.bat" <block> [android]
rem Sets YR_GPUTEST_TOL, YR_GPUTEST_DEPTH_TOL and YR_GPUTEST_ALLOW from the row
rem whose kind is gpu and whose name is <block>, only where they are not set yet
rem (an environment variable still wins). Rows are tab separated; columns 5, 6
rem and 7 are tol, depth_tol and allow. No row: nothing is set. With android,
rem the flags android_tol:<v> and android_allow:<v> (column 10) win over
rem tol and allow - values the S23 measured apart from windows vulkan.
rem NOTE: keep this file pure ASCII. The delims value below is one TAB.
for /f "usebackq eol=# tokens=1,2,5,6,7,10 delims=	" %%a in ("%~dp0..\tests\suite.tsv") do (
    if "%%a"=="gpu" if /i "%%b"=="%~1" (
        if /i "%~2"=="android" for %%g in (%%f) do for /f "tokens=1,2 delims=:" %%x in ("%%g") do (
            if "%%x"=="android_tol" if not defined YR_GPUTEST_TOL set "YR_GPUTEST_TOL=%%y"
            if "%%x"=="android_allow" if not defined YR_GPUTEST_ALLOW set "YR_GPUTEST_ALLOW=%%y"
        )
        if not defined YR_GPUTEST_TOL set "YR_GPUTEST_TOL=%%c"
        if not defined YR_GPUTEST_DEPTH_TOL set "YR_GPUTEST_DEPTH_TOL=%%d"
        if not defined YR_GPUTEST_ALLOW set "YR_GPUTEST_ALLOW=%%e"
    )
)
exit /b 0
