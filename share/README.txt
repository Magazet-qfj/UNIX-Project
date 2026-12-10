这个目录里的文件会被客户端用 FILE 命令下载。

放一个测试文件：
    echo hello > hello.txt

注意：
- 文件名不能包含 / 或 ..（服务端会拒绝，防止目录穿越）
- 大文件可以用 dd 生成：
      dd if=/dev/urandom of=big.bin bs=1024 count=1024
