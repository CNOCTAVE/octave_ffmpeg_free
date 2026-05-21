#include <string>
#include <algorithm>  // for std::find

// 定义跨平台路径分隔符
const char PATH_SEP1 = '/';   // Linux/macOS
const char PATH_SEP2 = '\\';  // Windows

/**
 * @brief 提取文件名后缀（不带点，推荐版）
 * @param filename 带路径/纯文件名（如/root/test.mp3、D:\file.tar.gz、README）
 * @return 后缀字符串（如mp3、tar.gz、空字符串）
 */
char* get_file_extension(char* filename_cstr) {
    std::string filename = filename_cstr;
    char* ret = (char*)"";
    if (filename.empty()) {
        return (char*)"";
    }

    // 从末尾查找最后一个点的位置
    auto dot_pos = filename.find_last_of('.');
    // 从末尾查找最后一个路径分隔符的位置（/或\）
    auto sep_pos = std::max(filename.find_last_of(PATH_SEP1), filename.find_last_of(PATH_SEP2));

    // 有效后缀的条件：
    // 1. 找到点  2. 点在路径分隔符之后  3. 点不是文件名的最后一个字符  4. 点不是文件名的第一个字符
    if (dot_pos != std::string::npos && dot_pos > sep_pos && dot_pos != filename.size() - 1) {
        ret = (char*)filename.substr(dot_pos + 1).c_str();
    }

    // 无有效后缀，返回空
    return ret;
}

char* get_file_extension(const char* filename_cstr) {
    return get_file_extension((char*)(filename_cstr));
}

/**
 * @brief 提取文件名后缀（带点，备用版）
 * @param filename 带路径/纯文件名
 * @return 后缀字符串（如.mp3、.tar.gz、空字符串）
 */
char* get_file_extension_with_dot(char* filename_cstr) {
    std::string ext = get_file_extension(filename_cstr);
    static std::string result;
    result = ext.empty() ? "" : ("." + ext);
    return (char*)result.c_str();
}

char* get_file_extension_with_dot(const char* filename_cstr) {
    return get_file_extension_with_dot((char*)(filename_cstr));
}
