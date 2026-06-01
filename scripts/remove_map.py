Import("env")

print("[REMOVE_MAP] 加载脚本")

# 在链接之前执行
def remove_map_flag(env):
    print("[REMOVE_MAP] 正在移除 -Map 参数")
    # 获取当前的链接器标志
    ldflags = env.get("LINKFLAGS", [])
    print(f"[REMOVE_MAP] 原始 LINKFLAGS: {ldflags[:5]}...")
    
    # 移除 -Map 相关的标志
    new_ldflags = []
    i = 0
    while i < len(ldflags):
        flag = ldflags[i]
        if flag.startswith("-Wl,-Map=") or flag.startswith("-Wl,--cref"):
            # 跳过这个标志
            print(f"[REMOVE_MAP] 移除标志: {flag}")
            i += 1
            # 如果 -Map= 后面的值是单独的参数，也跳过
            if i < len(ldflags) and not ldflags[i].startswith("-"):
                print(f"[REMOVE_MAP] 移除值: {ldflags[i]}")
                i += 1
        else:
            new_ldflags.append(flag)
            i += 1
    
    env.Replace(LINKFLAGS=new_ldflags)
    print(f"[REMOVE_MAP] 修改后 LINKFLAGS: {new_ldflags[:5]}...")
    
    # 也修改 LINKCOM
    linker_cmd = env.get("LINKCOM", "")
    if linker_cmd:
        import re
        new_linker_cmd = re.sub(r'-Wl,-Map="[^"]+"', '', linker_cmd)
        new_linker_cmd = re.sub(r'-Wl,-Map=[^\s]+', '', new_linker_cmd)
        env.Replace(LINKCOM=new_linker_cmd)
        print("[REMOVE_MAP] 已修改 LINKCOM")

# 添加到链接阶段
env.AddPreAction("link", remove_map_flag)

# 也在构建开始时尝试修改
remove_map_flag(env)