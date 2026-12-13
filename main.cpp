#ifndef DONT_USE_STB
    #include <mod/thirdparty/stb_sprintf.h>
    #define sprintf stbsp_sprintf
    #define snprintf stbsp_snprintf
#endif
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h> // mkdir
#include <sys/sendfile.h> // sendfile
#include <fcntl.h> // "open" flags
#include <android/looper.h> // ALooper
#include <dlfcn.h>
#include <limits.h>
#include <errno.h>
#include <vector>
#include <string>
#include <unordered_map>
#include <sys/system_properties.h>

#include <aml.h>
#include <defines.h>
#include <modpaks.h>
#include <mls.h>
#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>

#include <jnifn.h>

// Should be after config.h in main.cpp
#include <icfg_desc.h>
// Should be after config.h in main.cpp

#include <interfaces.h>
#include <modslist.h>

#ifndef AML_PATH_MAX
    #ifdef PATH_MAX
        #define AML_PATH_MAX PATH_MAX
    #else
        #define AML_PATH_MAX 4096
    #endif
#endif

pid_t g_MainThreadID = 0;
bool g_bShowUpdatedToast = false, g_bShowUpdateFailedToast = false, g_bEnableFileDownloads = false;
bool g_bCrashAML, g_bNoMods, g_bSimplerCrashLog = false, g_bNoSPInLog, g_bNoModsInLog, g_bMLSOnlyManualSaves, g_bDumpAllThreads, g_bEHUnwind, g_bMoreRegsInfo, g_bUnixBacktrace = false;
int g_nEnableNews = 0, g_nDownloadTimeout = 0;
int g_nAndroidSDKVersion = 0, g_nFailedToLoad = 0, g_nLatestDownloadErrorCode = 0;
ConfigEntry* g_pLastNewsId = NULL;
char g_szInternalStoragePath[256]{0},
     g_szAppName[256]{0},
     g_szFakeAppName[256]{0},
     g_szNativeLibPath[512]{0},
     g_szModsDir[256]{0},
     g_szInternalModsDir[256]{0},
     g_szAndroidDataRootDir[256]{0},
     g_szAndroidDataDir[256]{0},
     g_szCfgPath[256]{0},
     g_szFastman92Android[256]{0},
     g_szDataDirPath[256]{0},
     g_szNewsString[512]{0};
const char* g_szDataDir = g_szDataDirPath;
char g_szUserAgent[256]{0};

// خيارات التحكم بملف ModLoaderCore (0 = إيقاف، 1 = تفعيل)
static int g_nUpdateCoreConfig = 1;
static int g_nShowModsDetailsInConfig = 0;
static std::vector<std::string> g_ReportLoadedMods;
static std::vector<std::string> g_ReportCopiedOrReplaced;
static std::vector<std::string> g_ReportSkippedUnchanged;
static std::vector<std::string> g_ReportDeletedMods;

static void ResetModsDetailsTracking()
{
    g_ReportLoadedMods.clear();
    g_ReportCopiedOrReplaced.clear();
    g_ReportSkippedUnchanged.clear();
    g_ReportDeletedMods.clear();
}

static bool CoreConfigFileExists()
{
    if(g_szCfgPath[0] == 0) return false;
    char pathBuf[AML_PATH_MAX];
    const char* exts[] = { ".ini", ".cfg", "" };
    for(int i = 0; i < 3; ++i)
    {
        int len = snprintf(pathBuf, sizeof(pathBuf), "%s/ModLoaderCore%s", g_szCfgPath, exts[i]);
        if(len > 0 && len < (int)sizeof(pathBuf) && access(pathBuf, F_OK) == 0)
        {
            return true;
        }
    }
    return false;
}

static void WriteModsDetailsToCoreConfig(Config* targetCfg)
{
    if(!targetCfg || g_nShowModsDetailsInConfig == 0) return;

    char keyBuf[KEY_SECTION_BUFFER_C];

    // 1. المودات التي تم تحميلها
    if(g_ReportLoadedMods.empty())
    {
        targetCfg->Bind("Status", "", "LoadedMods")->SetString("NoModsLoaded");
        targetCfg->ClearLast();
    }
    else
    {
        targetCfg->Bind("Count", 0, "LoadedMods")->SetInt((int)g_ReportLoadedMods.size());
        targetCfg->ClearLast();
        for(size_t i = 0; i < g_ReportLoadedMods.size(); ++i)
        {
            snprintf(keyBuf, sizeof(keyBuf), "Mod_%zu", i + 1);
            targetCfg->Bind(keyBuf, "", "LoadedMods")->SetString(g_ReportLoadedMods[i].c_str());
            targetCfg->ClearLast();
        }
    }

    // 2. ما تم نسخه أو استبداله أو عدم استبداله
    if(g_ReportCopiedOrReplaced.empty())
    {
        targetCfg->Bind("ReplacedStatus", "", "CopiedOrReplaced")->SetString("NothingCopiedOrReplaced");
        targetCfg->ClearLast();
    }
    else
    {
        targetCfg->Bind("ReplacedCount", 0, "CopiedOrReplaced")->SetInt((int)g_ReportCopiedOrReplaced.size());
        targetCfg->ClearLast();
        for(size_t i = 0; i < g_ReportCopiedOrReplaced.size(); ++i)
        {
            snprintf(keyBuf, sizeof(keyBuf), "Action_%zu", i + 1);
            targetCfg->Bind(keyBuf, "", "CopiedOrReplaced")->SetString(g_ReportCopiedOrReplaced[i].c_str());
            targetCfg->ClearLast();
        }
    }

    if(!g_ReportSkippedUnchanged.empty())
    {
        targetCfg->Bind("UnchangedCount", 0, "CopiedOrReplaced")->SetInt((int)g_ReportSkippedUnchanged.size());
        targetCfg->ClearLast();
        for(size_t i = 0; i < g_ReportSkippedUnchanged.size(); ++i)
        {
            snprintf(keyBuf, sizeof(keyBuf), "Unchanged_%zu", i + 1);
            targetCfg->Bind(keyBuf, "", "CopiedOrReplaced")->SetString(g_ReportSkippedUnchanged[i].c_str());
            targetCfg->ClearLast();
        }
    }

    // 3. ما تم حذفه أو عدم حذفه
    if(g_ReportDeletedMods.empty())
    {
        targetCfg->Bind("DeletedStatus", "", "DeletedMods")->SetString("NothingDeleted");
        targetCfg->ClearLast();
    }
    else
    {
        targetCfg->Bind("DeletedCount", 0, "DeletedMods")->SetInt((int)g_ReportDeletedMods.size());
        targetCfg->ClearLast();
        for(size_t i = 0; i < g_ReportDeletedMods.size(); ++i)
        {
            snprintf(keyBuf, sizeof(keyBuf), "Deleted_%zu", i + 1);
            targetCfg->Bind(keyBuf, "", "DeletedMods")->SetString(g_ReportDeletedMods[i].c_str());
            targetCfg->ClearLast();
        }
    }
}

jobject appContext = NULL;
JNIEnv* g_env = NULL;
std::unordered_map<std::string, jobject> g_InjectedInstances;

// Main
static ModInfo modinfoLocal("net.rusjj.aml", "AML Core", "1.4.1", "RusJJ aka [-=KILL MAN=-]");
ModInfo* amlmodinfo = &modinfoLocal;

// يجب أن يكون قبل Config لأن Config::Config يستخدم icfg
static CFG icfgLocal; ICFG* icfg = &icfgLocal;
Config* cfg = NULL;   // بدون static، لأن باقي الملفات تستخدم extern Config* cfg

inline size_t __strlen(const char *str)
{
    const char* s = str;
    while(*s) ++s;
    return (s - str);
}

inline bool __ispathdel(char s)
{
    return (s == '\\' || s == '/');
}

inline void __pathback(char *str)
{
    const char* s = str;
    uint16_t i = 0;
    while(*s) ++s;
    while(s != str)
    {
        if(!__ispathdel(*(--s))) break;
    }
    while(s != str)
    {
        if(__ispathdel(*(--s)))
        {
            i = (uint16_t)(s - str);
        }
        else if(i != 0) break;
    }
    if(i > 0) str[i] = 0;
}

inline bool EndsWith(const char* base, const char* str)
{
    int blen = strlen(base), slen = strlen(str);
    return (blen >= slen) && (!strcmp(base + blen - slen, str));
}

inline bool EndsWithSO(const char* base)
{
    int blen = strlen(base);
    return (blen >= 3) && (!strcmp(base + blen - 3, ".so"));
}

inline bool CopyFileFaster(const char* file, const char* dest)
{
    int inFd = open(file, O_RDONLY | O_CLOEXEC);
    if(inFd < 0) return false;
    struct stat statBuf;
    fstat(inFd, &statBuf);
    int outFd = open(dest, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, statBuf.st_mode);
    if(outFd < 0)
    {
        close(inFd);
        return false;
    }

    off_t bytesLeft = statBuf.st_size;
    unsigned char errors = 0;
    while(bytesLeft > 0)
    {
        ssize_t bytesCopied = sendfile(outFd, inFd, NULL, bytesLeft);
        if(bytesCopied > 0) bytesLeft -= bytesCopied;
        else if(bytesCopied == 0) break;
        else
        {
            ++errors;
            if(errors < 5 && (errno == EINTR || errno == EAGAIN) ) continue;
            break; // Unrecoverable error
        }
    }

    close(inFd);
    close(outFd);
    return (bytesLeft <= 0);
}

inline bool CopyFile(const char* file, const char* dest)
{
    FILE* source = fopen(file, "rb");
    if(source == NULL) return false;
    FILE* target = fopen(dest, "wb");
    if(target == NULL) 
    {
        fclose(source);
        return false;
    }

    int ch;
    while((ch = fgetc(source)) != EOF)
    {
        if(fputc(ch, target) == EOF)
        {
            fclose(source);
            fclose(target);
            return false;
        }
    }

    bool success = !ferror(source) && !ferror(target) && fclose(target) == 0;
    fclose(source);
    return success;
}

bool AML_CopyFile(const char* file, const char* dest)
{
    return (CopyFileFaster(file, dest) || CopyFile(file, dest));
}

inline bool HasFakeAppName()
{
    return (g_szFakeAppName[0] != 0 && strlen(g_szFakeAppName) > 5);
}

static bool CopyJStringUTF(JNIEnv* env, jstring str, char* out, size_t outLen, bool lowercase = false)
{
    if(!env || !str || !out || outLen == 0) return false;

    const char* tmp = env->GetStringUTFChars(str, NULL);
    if(!tmp)
    {
        if(env->ExceptionCheck()) env->ExceptionClear();
        return false;
    }

    size_t i = 0;
    if(lowercase)
    {
        for(; tmp[i] != 0 && i < outLen - 1; ++i)
        {
            out[i] = (char)tolower((unsigned char)tmp[i]);
        }
        out[i] = 0;
    }
    else
    {
        snprintf(out, outLen, "%s", tmp);
    }

    env->ReleaseStringUTFChars(str, tmp);
    return true;
}

typedef const char* (*SpecificGameFn)();
void LoadMods(const char* path)
{
    ModInfo* pModInfo = NULL;
    SpecificGameFn maybeINeedAGame = NULL;
    GetModInfoFn modInfoFn = NULL;

    char buf[AML_PATH_MAX], dataBuf[AML_PATH_MAX];
    DIR* dir = opendir(path);
    if (dir != NULL)
    {
        logger->Info("Loading mods from %s", path);
        struct dirent *diread; void* handle;
        const char* gameName = HasFakeAppName() ? g_szFakeAppName : g_szAppName;

        // قائمة لتخزين أسماء الملفات الموجودة حالياً في مجلد المصدر (لتنظيف الملفات المحذوفة لاحقاً)
        std::vector<std::string> sourceFiles;

        while ((diread = readdir(dir)) != NULL)
        {
            if(diread->d_name[0] == '.' &&
                (diread->d_name[1] == '.' || diread->d_name[1] == 0)) continue; // Skip . and ..
            if(!EndsWithSO(diread->d_name))
            {
                continue;
            }

            sourceFiles.push_back(diread->d_name); // حفظ اسم الملف في القائمة

            int srcLen = snprintf(buf, sizeof(buf), "%s/%s", path, diread->d_name);
            int tmpLen = snprintf(dataBuf, sizeof(dataBuf), "%s/%s", g_szDataDir, diread->d_name);
            if(srcLen < 0 || srcLen >= (int)sizeof(buf) || tmpLen < 0 || tmpLen >= (int)sizeof(dataBuf))
            {
                logger->Error("Skipping mod %s: path is too long", diread->d_name);
                continue;
            }

            // تحقق مما إذا كان يجب نسخ الملف (عند عدم وجوده أو عند تغير الحجم أو تاريخ التعديل)
            struct stat srcStat, dstStat;
            bool shouldCopy = true;
            bool existedInData = false;

            if (stat(buf, &srcStat) != 0)
            {
                logger->Error("Skipping mod %s: failed to stat source file", diread->d_name);
                continue;
            }

            if (stat(dataBuf, &dstStat) == 0)
            {
                existedInData = true;
                // لا نعيد النسخ إلا إذا اختلف الحجم أو كان ملف المصدر أحدث من الوجهة
                if (dstStat.st_size == srcStat.st_size && dstStat.st_mtime >= srcStat.st_mtime)
                {
                    shouldCopy = false;
                }
            }
            else if (errno != ENOENT)
            {
                logger->Error("Warning: failed to stat destination %s (errno=%d), attempting copy", dataBuf, errno);
            }

            if (shouldCopy)
            {
                if(!CopyFileFaster(buf, dataBuf) && !CopyFile(buf, dataBuf))
                {
                    logger->Error("File %s failed to be copied!", diread->d_name);
                    continue;
                }
                chmod(dataBuf, S_IRUSR | S_IWUSR | S_IXUSR | S_IRGRP | S_IWGRP | S_IXGRP);

                if(g_nShowModsDetailsInConfig != 0)
                {
                    std::string entry = existedInData
                        ? (std::string("Replaced: ") + diread->d_name)
                        : (std::string("Copied: ") + diread->d_name);
                    g_ReportCopiedOrReplaced.push_back(entry);
                }
            }
            else if(g_nShowModsDetailsInConfig != 0)
            {
                g_ReportSkippedUnchanged.push_back(diread->d_name);
            }

            handle = dlopen(dataBuf, RTLD_NOW); // تحميل المود في الذاكرة
            if(!handle)
            {
                logger->Error("Failed to load mod %s: %s", diread->d_name, dlerror());
                continue;
            }

            bool keepLoaded = false;
            modInfoFn = (GetModInfoFn)dlsym(handle, "__GetModInfo");
            if(modInfoFn != NULL)
            {
                pModInfo = modInfoFn();
                if(pModInfo == NULL)
                {
                    logger->Error("Mod %s returned NULL from __GetModInfo!", diread->d_name);
                }
                else
                {
                    maybeINeedAGame = (SpecificGameFn)dlsym(handle, "__INeedASpecificGame");
                    const char* requiredGame = maybeINeedAGame ? maybeINeedAGame() : NULL;
                    if(requiredGame != NULL && requiredGame[0] != 0 && strcmp(requiredGame, gameName) != 0)
                    {
                        logger->Error("Mod (GUID %s) built for the game %s!", pModInfo->GUID(), requiredGame);
                    }
                    else if(!modlist->AddMod(pModInfo, handle, buf))
                    {
                        logger->Error("Mod (GUID %s) is already loaded!", pModInfo->GUID());
                    }
                    else
                    {
                        logger->Info("Mod (GUID %s) has been preprocessed.", pModInfo->GUID());
                        if(g_nShowModsDetailsInConfig != 0)
                        {
                            g_ReportLoadedMods.push_back(std::string(diread->d_name) + " (" + pModInfo->GUID() + ")");
                        }
                        keepLoaded = true;
                    }
                }
            }
            if(!keepLoaded)
            {
                dlclose(handle);
            }
        }
        closedir(dir);

        // --- إضافة ميزة: حذف الملفات من المجلد الداخلي إذا تم حذفها من المجلد الأساسي ---
        DIR* dataDir = opendir(g_szDataDir);
        if(dataDir != NULL)
        {
            while ((diread = readdir(dataDir)) != NULL)
            {
                if(diread->d_name[0] == '.' && (diread->d_name[1] == '.' || diread->d_name[1] == 0)) continue;
                if(!EndsWithSO(diread->d_name)) continue;

                bool foundInSource = false;
                for(const auto& srcFile : sourceFiles)
                {
                    if(srcFile == diread->d_name)
                    {
                        foundInSource = true;
                        break;
                    }
                }

                // إذا لم يتم العثور على الملف في مجلد المصدر، فهذا يعني أن المستخدم حذفه، لذا نقوم بحذفه من المجلد الداخلي أيضاً
                if(!foundInSource)
                {
                    char deletePath[AML_PATH_MAX];
                    int delLen = snprintf(deletePath, sizeof(deletePath), "%s/%s", g_szDataDir, diread->d_name);
                    if(delLen > 0 && delLen < (int)sizeof(deletePath) && remove(deletePath) == 0)
                    {
                        logger->Info("Cleaned up removed mod from data: %s", diread->d_name);
                        if(g_nShowModsDetailsInConfig != 0)
                        {
                            g_ReportDeletedMods.push_back(diread->d_name);
                        }
                    }
                }
            }
            closedir(dataDir);
        }
    }
    else
    {
        logger->Error("Failed to load mods: unable to open directory");
    }
}

extern ModDesc* pLastModProcessed;

void StartSignalHandler();
void HookALog();
JavaVM *g_pJavaVM = NULL;
void *g_pJavaReserved = NULL;

extern bool bAndroidLog_OnlyImportant, bAndroidLog_NoAfter, bAML_HasFastmanModified;
bool g_bAMLStarted = false;

pthread_key_t g_JNIThreadKey;
static pthread_once_t g_JNIKeyOnce = PTHREAD_ONCE_INIT;
static void DetachJNIOnThreadExit(void* env)
{
    if(env && g_pJavaVM) g_pJavaVM->DetachCurrentThread();
}
static void CreateJNIThreadKey()
{
    pthread_key_create(&g_JNIThreadKey, DetachJNIOnThreadExit);
}
JNIEnv* GetCurrentJNI()
{
    pthread_once(&g_JNIKeyOnce, CreateJNIThreadKey);
    
    JNIEnv* env = (JNIEnv*)pthread_getspecific(g_JNIThreadKey);
    if(env) return env;

    if(g_pJavaVM)
    {
        if(g_pJavaVM->GetEnv((void**)&env, JNI_VERSION_1_6) == JNI_OK && env) return env;
        if(g_pJavaVM->AttachCurrentThread(&env, NULL) == 0 && env)
        {
            pthread_setspecific(g_JNIThreadKey, env);
            return env;
        }
    }
    return NULL;
}

jobject g_GlobalContext = NULL;
jobject GetCurrentContext()
{
    if(g_GlobalContext) return g_GlobalContext;

    JNIEnv* env = GetCurrentJNI();
    if(!env) return NULL;

    jclass activityThread = env->FindClass("android/app/ActivityThread");
    if(!activityThread) { if(env->ExceptionCheck()) env->ExceptionClear(); return NULL; }
    jmethodID currentActivityThread = env->GetStaticMethodID(activityThread, "currentActivityThread", "()Landroid/app/ActivityThread;");
    if(!currentActivityThread) { if(env->ExceptionCheck()) env->ExceptionClear(); env->DeleteLocalRef(activityThread); return NULL; }
    jobject activityThreadObj = env->CallStaticObjectMethod(activityThread, currentActivityThread);
    if(env->ExceptionCheck()) env->ExceptionClear();
    if(!activityThreadObj) { env->DeleteLocalRef(activityThread); return NULL; }
    jmethodID getApplication = env->GetMethodID(activityThread, "getApplication", "()Landroid/app/Application;");
    if(!getApplication) { if(env->ExceptionCheck()) env->ExceptionClear(); env->DeleteLocalRef(activityThreadObj); env->DeleteLocalRef(activityThread); return NULL; }

    jobject localContext = env->CallObjectMethod(activityThreadObj, getApplication);
    if(env->ExceptionCheck()) env->ExceptionClear();
    if(localContext) g_GlobalContext = env->NewGlobalRef(localContext);
    if(localContext) env->DeleteLocalRef(localContext);
    env->DeleteLocalRef(activityThreadObj);
    env->DeleteLocalRef(activityThread);
    return g_GlobalContext;
}

jobject g_GlobalActivity = NULL;
jobject GetCurrentActivity()
{
    if(g_GlobalActivity) return g_GlobalActivity;

    JNIEnv* env = GetCurrentJNI();
    if(!env) return NULL;

    jclass activityThreadClass = env->FindClass("android/app/ActivityThread");
    jmethodID currentActivityThreadMethod = env->GetStaticMethodID(activityThreadClass, "currentActivityThread", "()Landroid/app/ActivityThread;");
    jobject activityThreadObj = env->CallStaticObjectMethod(activityThreadClass, currentActivityThreadMethod);
    if(!activityThreadObj)
    {
        env->DeleteLocalRef(activityThreadClass);
        return NULL;
    }
    
    jfieldID mActivitiesField = env->GetFieldID(activityThreadClass, "mActivities", "Landroid/util/ArrayMap;");
    if(!mActivitiesField)
    {
        env->ExceptionClear();
        env->DeleteLocalRef(activityThreadObj);
        env->DeleteLocalRef(activityThreadClass);
        return NULL;
    }
    
    jobject mActivities = env->GetObjectField(activityThreadObj, mActivitiesField);
    if(!mActivities)
    {
        env->DeleteLocalRef(activityThreadObj);
        env->DeleteLocalRef(activityThreadClass);
        return NULL;
    }

    jclass arrayMapClass = env->GetObjectClass(mActivities);
    jmethodID isEmptyMethod = env->GetMethodID(arrayMapClass, "isEmpty", "()Z");
    
    if(env->CallBooleanMethod(mActivities, isEmptyMethod))
    {
        env->DeleteLocalRef(arrayMapClass);
        env->DeleteLocalRef(mActivities);
        env->DeleteLocalRef(activityThreadObj);
        env->DeleteLocalRef(activityThreadClass);
        return NULL;
    }

    jmethodID valueAtMethod = env->GetMethodID(arrayMapClass, "valueAt", "(I)Ljava/lang/Object;");
    jobject activityClientRecord = env->CallObjectMethod(mActivities, valueAtMethod, 0);
    if(!activityClientRecord)
    {
        env->DeleteLocalRef(arrayMapClass);
        env->DeleteLocalRef(mActivities);
        env->DeleteLocalRef(activityThreadObj);
        env->DeleteLocalRef(activityThreadClass);
        return NULL;
    }

    jclass acrClass = env->GetObjectClass(activityClientRecord);
    jfieldID activityField = env->GetFieldID(acrClass, "activity", "Landroid/app/Activity;");
    g_GlobalActivity = env->GetObjectField(activityClientRecord, activityField);
    if(g_GlobalActivity) g_GlobalActivity = env->NewGlobalRef(g_GlobalActivity);

    env->DeleteLocalRef(arrayMapClass);
    env->DeleteLocalRef(mActivities);
    env->DeleteLocalRef(activityClientRecord);
    env->DeleteLocalRef(acrClass);
    env->DeleteLocalRef(activityThreadObj);
    env->DeleteLocalRef(activityThreadClass);

    return g_GlobalActivity;
}

AAssetManager* g_AssetManager = NULL;
AAssetManager* GetCurrentAssetManager()
{
    if(g_AssetManager) return g_AssetManager;

    JNIEnv* env = GetCurrentJNI();
    if(!env) return NULL;
    
    return ( g_AssetManager = GetAssetManager(env) );
}

struct LibraryLoadData
{
    LibraryLoadData() : initMembersList(NULL), initMembersCount(0) { }
    typedef void(*initArrayMember)();

    initArrayMember* initMembersList;
    int initMembersCount;
};
static LibraryLoadData g_LoadDatas[2];
void AML_PostLoadLib(int libNum)
{
    libNum--;

    const int size = g_LoadDatas[libNum].initMembersCount;
    for(int i = 0; i < size; ++i)
    {
        g_LoadDatas[libNum].initMembersList[i]();
    }
}

void* AML_dlopen(const char* lib, int libNum)
{
    return dlopen(lib, RTLD_NOW);
}

void StartAMLRightNow(const char* libName1 = NULL, const char* libName2 = NULL)
{
    if(g_bAMLStarted)
    {
        logger->Error("Something was trying to boot-up AML again.");
        return;
    }

    logger->SetTag("AndroidModLoader");
    jstring jTmp;

    /* JNI Environment */
    if (g_pJavaVM->GetEnv(reinterpret_cast<void**>(&g_env), JNI_VERSION_1_6) != JNI_OK)
    {
        logger->Error("Cannot get JNI Environment!");
        return;
    }

    /* Application Context */
    jobject localContext = ::GetGlobalContext(g_env);
    if(localContext == NULL)
    {
        logger->Error("Failed to resolve Android application context.");
        return;
    }
    appContext = g_env->NewGlobalRef(localContext);
    g_env->DeleteLocalRef(localContext);
    if(appContext == NULL)
    {
        logger->Error("AML Library should be loaded in \"onCreate\" or by injecting it directly into the main game library!");
        return;
    }

    // Preload libs
    void *lib1 = NULL, *lib2 = NULL;
    if(libName1 && libName1[0])
    {
        lib1 = AML_dlopen(libName1, 1);
    }
    if(libName2 && libName2[0])
    {
        lib2 = AML_dlopen(libName2, 2);
    }
    
    /* Must Have for mods */
    modlist->AddMod(amlmodinfo, 0, "localpath (core)");
    interfaces->Register("AMLInterface", aml);
    interfaces->Register("AMLConfig", icfg);

    /* Internal Storage */
    jobject storageDir = GetStorageDir(g_env);
    jTmp = GetAbsolutePath(g_env, storageDir);
    if(!CopyJStringUTF(g_env, jTmp, g_szInternalStoragePath, sizeof(g_szInternalStoragePath)))
    {
        logger->Error("Failed to determine internal storage path.");
        if(jTmp) g_env->DeleteLocalRef(jTmp);
        if(storageDir) g_env->DeleteLocalRef(storageDir);
        return;
    }
    if(jTmp) g_env->DeleteLocalRef(jTmp);
    if(storageDir) g_env->DeleteLocalRef(storageDir);

    /* Package Name */
    jTmp = GetPackageName(g_env, appContext);
    if(!CopyJStringUTF(g_env, jTmp, g_szAppName, sizeof(g_szAppName), true))
    {
        logger->Error("Failed to determine package name.");
        if(jTmp) g_env->DeleteLocalRef(jTmp);
        return;
    }
    if(jTmp) g_env->DeleteLocalRef(jTmp);
    logger->Info("Determined app info: %s", g_szAppName);

  #ifdef FASTMAN92_CODE
    /* Fastman92 Part */
    bAML_HasFastmanModified = GetExternalFilesDir_FLA(g_env, appContext, g_szFastman92Android, sizeof(g_szFastman92Android));
    __pathback(g_szFastman92Android);

    // Android/data/... dir
    snprintf(g_szAndroidDataRootDir, sizeof(g_szAndroidDataRootDir), "%s/", g_szFastman92Android);
    
    // Android/data/.../mods dir
    snprintf(g_szModsDir, sizeof(g_szModsDir), "%s/mods/", g_szFastman92Android);
    mkdir(g_szModsDir, 0777);

    // Android/data/.../files dir
    snprintf(g_szAndroidDataDir, sizeof(g_szAndroidDataDir), "%s/files/", g_szFastman92Android);
    mkdir(g_szAndroidDataDir, 0777);
    
    // Android/data/.../configs dir
    snprintf(g_szCfgPath, sizeof(g_szCfgPath), "%s/configs/", g_szFastman92Android);
    mkdir(g_szCfgPath, 0777);
  #else
    /* Create a folder in /Android/data/.../ */
    snprintf(g_szAndroidDataRootDir, sizeof(g_szAndroidDataRootDir), "%s/Android/data/%s/", g_szInternalStoragePath, g_szAppName);
    DIR* dir = opendir(g_szAndroidDataRootDir);
    if(dir != NULL) closedir(dir);
    else GetExternalFilesDir(g_env, appContext);

    /* Create "mods" folder in /Android/data/.../ */
    snprintf(g_szModsDir, sizeof(g_szModsDir), "%s/Android/data/%s/mods/", g_szInternalStoragePath, g_szAppName);
    mkdir(g_szModsDir, 0777);

    /* Create "files" folder in /Android/data/.../ */
    snprintf(g_szAndroidDataDir, sizeof(g_szAndroidDataDir), "%s/Android/data/%s/files/", g_szInternalStoragePath, g_szAppName);
    mkdir(g_szAndroidDataDir, 0777);

    /* Create "configs" folder in /Android/data/.../ */
    snprintf(g_szCfgPath, sizeof(g_szCfgPath), "%s/Android/data/%s/configs/", g_szInternalStoragePath, g_szAppName);
    mkdir(g_szCfgPath, 0777);
  #endif

    /* root/data/data Folder */
    jobject filesDir = GetFilesDir(g_env, appContext);
    jstring filesPath = GetAbsolutePath(g_env, filesDir);
    if(!CopyJStringUTF(g_env, filesPath, g_szDataDirPath, sizeof(g_szDataDirPath)))
    {
        logger->Error("Failed to determine app data path.");
        if(filesPath) g_env->DeleteLocalRef(filesPath);
        if(filesDir) g_env->DeleteLocalRef(filesDir);
        return;
    }
    if(filesPath) g_env->DeleteLocalRef(filesPath);
    if(filesDir) g_env->DeleteLocalRef(filesDir);

    /* AML Config */
    logger->Info("Reading core config...");
    bool bConfigAlreadyExists = CoreConfigFileExists();
    if(!cfg) cfg = new Config("ModLoaderCore");
    cfg->Init();

    // 1 = تفعيل تجديد وحفظ ModLoaderCore، 0 = إيقاف تجديده وحفظه
    ConfigEntry* pUpdateCfgEntry = cfg->Bind("UpdateCoreConfig", 1);
    g_nUpdateCoreConfig = pUpdateCfgEntry->GetInt() ? 1 : 0;
    pUpdateCfgEntry->SetInt(g_nUpdateCoreConfig);
    cfg->ClearLast();

    // 1 = إظهار تفاصيل المودات المحمّلة والمستبدلة والمحذوفة داخل ModLoaderCore، 0 = إخفاء
    ConfigEntry* pDetailsEntry = cfg->Bind("ShowModsDetailsInConfig", 0);
    g_nShowModsDetailsInConfig = pDetailsEntry->GetInt() ? 1 : 0;
    pDetailsEntry->SetInt(g_nShowModsDetailsInConfig);
    cfg->ClearLast();

    ResetModsDetailsTracking();

    cfg->Bind("l", "")->SetString("o"); cfg->ClearLast();
    cfg->Bind("l", "")->SetString("o"); cfg->ClearLast();
    bool bHasChangedCfgAuthor = cfg->IsValueChanged();
    cfg->Bind("Version", "")->SetString(amlmodinfo->VersionString()); cfg->ClearLast();
    cfg->Bind("LaunchedTimeStamp", 0)->SetInt((int)time(NULL)); cfg->ClearLast();
    cfg->Bind("FakePackageName", "")->GetString(g_szFakeAppName, sizeof(g_szFakeAppName)); cfg->ClearLast();
    snprintf(g_szInternalModsDir, sizeof(g_szInternalModsDir), "%s/%s/%s", g_szInternalStoragePath, cfg->Bind("InternalModsFolder", "AMLMods")->GetString(), g_szAppName); cfg->ClearLast();
    bool internalModsPriority = cfg->GetBool("InternalModsFirst", true);
    logger->ToggleOutput(cfg->GetBool("EnableLogcats", true));
    
    // تعطيل إعدادات الإنترنت والأخبار نهائياً
    g_bShowUpdatedToast = false;
    g_bShowUpdateFailedToast = false;
    g_bEnableFileDownloads = false;
    g_nEnableNews = 0;
    g_nDownloadTimeout = 0;

    g_bCrashAML = cfg->GetBool("CrashAML", false, "DevTools");
    g_bNoMods = cfg->GetBool("DontLoadMods", false, "DevTools");
    g_bNoSPInLog = cfg->GetBool("NoStackInCrashLog", false, "DevTools");
    g_bNoModsInLog = cfg->GetBool("NoModsInCrashLog", false, "DevTools");
    g_bMLSOnlyManualSaves = cfg->GetBool("MLSOnlyManualSaves", false, "DevTools");
    g_bDumpAllThreads = cfg->GetBool("CrashLogFromAllThreads", true, "DevTools");
    g_bEHUnwind = cfg->GetBool("EHUnwindCrashLog", false, "DevTools");
    g_bMoreRegsInfo = cfg->GetBool("MoreRegistersInfo", true, "DevTools");

    /* Android version */
    char sdk_ver_str[92];
    if(__system_property_get("ro.build.version.sdk", sdk_ver_str))
    {
        g_nAndroidSDKVersion = atoi(sdk_ver_str);
    }
    else if(g_nAndroidSDKVersion == 0)
    {
        if(__system_property_get("ro.build.version.release", sdk_ver_str))
        {
            g_nAndroidSDKVersion = atoi(sdk_ver_str);
        }
        else
        {
            jclass versionClass = g_env->FindClass("android/os/Build$VERSION");
            jfieldID sdkIntFieldID = g_env->GetStaticFieldID(versionClass, "SDK_INT", "I");
            g_nAndroidSDKVersion = g_env->GetStaticIntField(versionClass, sdkIntFieldID);
            g_env->DeleteLocalRef(versionClass);
        }
    }

    /* Signal Handler */
    if(cfg->GetBool("SignalHandler", true))
    {
        g_pAML->AddFeature("SIGNAL");
        StartSignalHandler();
    }

    /* Log Hook */
    bAndroidLog_OnlyImportant = !cfg->GetBool("PrintLogsToFile_Verbose", false);
    bAndroidLog_NoAfter = cfg->GetBool("PrintLogsToFile_NoLogCat", false);
    if(cfg->GetBool("PrintLogsToFile", false))
    {
        g_pAML->AddFeature("LOGHOOK");
        HookALog();
    }

    /* Mods */
    logger->Info("Working with mods...");
    if(!g_bNoMods)
    {
        MLS::LoadFile();
        if(g_szInternalModsDir[0] != 0)
        {
            LoadMods(internalModsPriority ? g_szInternalModsDir : g_szModsDir);
            LoadMods(internalModsPriority ? g_szModsDir : g_szInternalModsDir);
        }
        else
        {
            LoadMods(g_szModsDir);
        }
    }

    /* Check dependencies */
    logger->Info("Checking for dependencies...");
    modlist->ProcessDependencies();
    
    /* Process features */
    #ifdef __XDL
        g_pAML->AddFeature("XDL");
    #endif
    if(g_pAML->IsGameFaked()) g_pAML->AddFeature("FAKEGAME");
    if(bHasChangedCfgAuthor) g_pAML->AddFeature("STEALER");
    if(!logger->HasOutput()) g_pAML->AddFeature("NOLOGGING");

    /* All mods are sorted and should be loaded! */
    if(!g_bNoMods)
    {
        modlist->ProcessPreLoading();
        modlist->ProcessLoading();
        modlist->OnAllModsLoaded();
        logger->Info("Mods were launched!");
    }
    pLastModProcessed = NULL;

    // كتابة تفاصيل المودات وحفظ ملف ModLoaderCore إذا كان التجديد مفعلاً (1) أو عند إنشائه لأول مرة
    if(g_nUpdateCoreConfig != 0 || !bConfigAlreadyExists)
    {
        WriteModsDetailsToCoreConfig(cfg);
        cfg->Save();
    }

    #ifdef AML32
        snprintf(g_szUserAgent, sizeof(g_szUserAgent), "AndroidModLoader/%s (Android; ARM; ARM32)", amlmodinfo->VersionString());
    #else
        snprintf(g_szUserAgent, sizeof(g_szUserAgent), "AndroidModLoader/%s (Android; ARM; ARM64)", amlmodinfo->VersionString());
    #endif

    if(lib1)
    {
        AML_PostLoadLib(1);
        auto libEntry = (void(*)(JavaVM*, void*))dlsym(lib1, "JNI_OnLoad");
        if(libEntry) libEntry(g_pJavaVM, g_pJavaReserved);
    }
    if(lib2)
    {
        AML_PostLoadLib(2);
        auto libEntry = (void(*)(JavaVM*, void*))dlsym(lib2, "JNI_OnLoad");
        if(libEntry) libEntry(g_pJavaVM, g_pJavaReserved);
    }

    g_bAMLStarted = true;
}

extern "C" JNIEXPORT void JNICALL Java_net_rusjj_amlcore_launchAMLCore(JNIEnv *env, jclass clazz)
{
    StartAMLRightNow();
}

extern "C" JNIEXPORT void JNICALL Java_net_rusjj_amlcore_earlyLaunchAMLCore(JNIEnv *env, jclass clazz, jstring lib1, jstring lib2)
{
    const char* szLib1 = lib1 ? env->GetStringUTFChars(lib1, NULL) : NULL;
    const char* szLib2 = lib2 ? env->GetStringUTFChars(lib2, NULL) : NULL;

    StartAMLRightNow(szLib1, szLib2);

    if(lib1 && szLib1) env->ReleaseStringUTFChars(lib1, szLib1);
    if(lib2 && szLib2) env->ReleaseStringUTFChars(lib2, szLib2);
}

static ALooper* g_pJavaUILooper = NULL;
static int g_aJavaUIPipes[2];
struct JavaUIThreadTask { void (*fn)(void*); void* data; };
static int JavaUIThreadLoop(int fd, int events, void* data)
{
    JavaUIThreadTask task;
    if(read(fd, &task, sizeof(JavaUIThreadTask)) == sizeof(JavaUIThreadTask) && task.fn != NULL)
    {
        task.fn(task.data);
    }
    return 1;
}
static void InitJavaUIThreadLooper()
{
    g_pJavaUILooper = ALooper_forThread();
    if(g_pJavaUILooper)
    {
        ALooper_acquire(g_pJavaUILooper);
        pipe(g_aJavaUIPipes);
        ALooper_addFd(g_pJavaUILooper, g_aJavaUIPipes[0], ALOOPER_POLL_CALLBACK, ALOOPER_EVENT_INPUT, JavaUIThreadLoop, NULL);
    }
}
bool PushToJavaUIThread(void (*fn)(void*), void* data)
{
    if(!g_pJavaUILooper || !fn) return false;

    JavaUIThreadTask task = { fn, data };
    return ( write(g_aJavaUIPipes[1], &task, sizeof(task)) == sizeof(task) );
}

JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *reserved)
{
    g_pJavaVM = vm;
    g_pJavaReserved = reserved;

    g_MainThreadID = gettid();
    InitJavaUIThreadLooper();
    
    StartAMLRightNow();
    
    return JNI_VERSION_1_6;
}

void ClearIniPointers();
JNIEXPORT void JNI_OnUnload(JavaVM* vm, void* reserved)
{
    modlist->ProcessUnloading();
    ClearIniPointers();
}
