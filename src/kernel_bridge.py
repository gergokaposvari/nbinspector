"""Translate the local notebook frontend protocol to one persistent IPython kernel."""

import asyncio
import json
import os
import signal
import site
import subprocess
import sys
import traceback
from dataclasses import dataclass
from typing import Optional


OUTPUT_TYPES = {
    "stream", "display_data", "execute_result", "error", "clear_output",
    "update_display_data", "execute_input",
}


def send(protocol, message_type, content=None, **fields):
    frame = {"type": message_type, **fields}
    if content is not None:
        frame["content"] = content
    # Keep one physical line per message, even for multiline outputs and prompts.
    protocol.write(json.dumps(frame, separators=(",", ":"), allow_nan=False) + "\n")


@dataclass
class Execution:
    request: str
    reply: Optional[dict] = None
    idle: bool = False
    awaiting_input: bool = False


class ExecutionRouter:
    def __init__(self, client, protocol):
        self.client = client
        self.protocol = protocol
        self.execution = None

    def start(self, code):
        if self.execution is not None:
            raise RuntimeError("Received an execute request before the previous request completed")
        self.execution = Execution(self.client.execute(code, allow_stdin=True))

    def input(self, value):
        if self.execution is not None and self.execution.awaiting_input:
            self.client.input(value)
            self.execution.awaiting_input = False

    def matches(self, message):
        return (self.execution is not None
                and message["parent_header"].get("msg_id") == self.execution.request)

    def iopub(self, message):
        if not self.matches(message):
            return
        kind, content = message["msg_type"], message["content"]
        if kind in OUTPUT_TYPES:
            send(self.protocol, kind, content)
        elif kind == "status" and content["execution_state"] == "idle":
            self.execution.idle = True
            self.complete()

    def shell(self, message):
        if self.matches(message) and message["msg_type"] == "execute_reply":
            self.execution.reply = message["content"]
            self.complete()

    def stdin(self, message):
        if self.matches(message) and message["msg_type"] == "input_request":
            self.execution.awaiting_input = True
            send(self.protocol, "input_request", message["content"])

    def complete(self):
        # The shell reply can arrive before IOPub has delivered the last output.
        reply = self.execution.reply
        if self.execution.idle and reply is not None:
            self.execution = None
            send(self.protocol, "done", {
                "status": reply["status"],
                "execution_count": reply.get("execution_count"),
            })


async def forward(receive, route):
    while True:
        route(await receive())


async def handle_commands(commands, manager, router):
    while True:
        command = await commands.get()
        if isinstance(command, Exception):
            raise command
        kind = command["type"]
        if kind == "execute":
            router.start(command["code"])
        elif kind == "interrupt":
            await manager.interrupt_kernel()
        elif kind == "input":
            router.input(command["value"])
        elif kind == "cancel_input":
            # IPython treats this stdin reply as EOF rather than as an empty line.
            router.input("\x04")
        else:
            raise ValueError(f"Unknown frontend command: {kind!r}")


async def serve(manager, notebook_dir, scratch, protocol):
    loop = asyncio.get_running_loop()
    commands = asyncio.Queue()
    closing = asyncio.Event()
    stdin = sys.stdin.fileno()
    buffered = bytearray()

    def read_commands():
        data = os.read(stdin, 65536)
        if not data:
            loop.remove_reader(stdin)
            closing.set()
            return
        buffered.extend(data)
        start = 0
        while True:
            end = buffered.find(b"\n", start)
            if end < 0:
                break
            try:
                commands.put_nowait(json.loads(buffered[start:end]))
            except (UnicodeError, ValueError) as error:
                commands.put_nowait(error)
            start = end + 1
        if start:
            del buffered[:start]

    loop.add_reader(stdin, read_commands)
    loop.add_signal_handler(signal.SIGTERM, closing.set)
    stopping = asyncio.create_task(closing.wait())
    tasks = [stopping]
    client = None
    process = None
    try:
        kernel_env = dict(os.environ, IPYTHONDIR=os.path.join(scratch, "ipython"))
        await manager.start_kernel(cwd=notebook_dir, env=kernel_env, stdin=subprocess.DEVNULL,
                                   stdout=sys.stderr, stderr=sys.stderr)
        process = manager.provisioner.process
        # Jupyter starts the local kernel in its own session. The frontend needs
        # its process group too, in case the bridge cannot run its cleanup.
        send(protocol, "kernel_process", group=process.pid)
        exited = loop.run_in_executor(None, process.wait)
        client = manager.client()
        client.start_channels()
        ready = asyncio.create_task(client.wait_for_ready(timeout=15))
        tasks.append(ready)
        await asyncio.wait((stopping, ready, exited), return_when=asyncio.FIRST_COMPLETED)
        if stopping.done():
            return 0
        if exited.done():
            print(f"Kernel exited with code {exited.result()}", file=sys.stderr)
            send(protocol, "bridge_error", kind="kernel_died")
            return 1
        ready.result()

        router = ExecutionRouter(client, protocol)
        tasks.extend(asyncio.create_task(coroutine) for coroutine in (
            forward(client.get_iopub_msg, router.iopub),
            forward(client.get_shell_msg, router.shell),
            forward(client.get_stdin_msg, router.stdin),
            handle_commands(commands, manager, router),
        ))
        send(protocol, "ready")
        completed, _ = await asyncio.wait([*tasks[2:], stopping, exited],
                                          return_when=asyncio.FIRST_COMPLETED)
        if stopping.done():
            return 0
        if exited.done():
            print(f"Kernel exited with code {exited.result()}", file=sys.stderr)
            send(protocol, "bridge_error", kind="kernel_died")
            return 1
        for task in completed:
            task.result()
    finally:
        loop.remove_reader(stdin)
        for task in tasks:
            task.cancel()
        await asyncio.gather(*tasks, return_exceptions=True)
        try:
            if client is not None:
                client.stop_channels()
        finally:
            if manager.has_kernel:
                await manager.shutdown_kernel(now=True)
            if process is not None:
                # The kernel can also exit on its own, leaving subprocesses in its group.
                try:
                    os.killpg(process.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                send(protocol, "kernel_process", group=0)


def main(protocol):
    # The launcher uses -S so site startup can't write to the protocol before
    # stdout is redirected. Enable the selected venv's site-packages now.
    site.main()
    scratch = os.path.dirname(os.path.abspath(__file__))
    os.environ["JUPYTER_RUNTIME_DIR"] = scratch
    try:
        import ipykernel  # noqa: F401
        from jupyter_client import AsyncKernelManager
        from jupyter_client.kernelspec import KernelSpec, KernelSpecManager
    except ImportError:
        traceback.print_exc()
        send(protocol, "bridge_error", kind="dependencies")
        return 1

    class NotebookKernelSpec(KernelSpecManager):
        def get_kernel_spec(self, kernel_name):
            # Never resolve a user kernelspec that could point outside the selected venv.
            return KernelSpec(
                argv=[sys.executable, "-B", "-m", "ipykernel_launcher", "-f", "{connection_file}"],
                language="python", display_name="Python",
                metadata={"kernel_provisioner": {"provisioner_name": "local-provisioner"}},
            )

    manager = AsyncKernelManager(
        kernel_spec_manager=NotebookKernelSpec(), autorestart=False, ip="127.0.0.1",
        connection_file=os.path.join(scratch, "kernel.json"),
    )
    return asyncio.run(serve(manager, sys.argv[1], scratch, protocol))


if __name__ == "__main__":
    # Preserve protocol stdout on a non-inheritable descriptor. Both Python
    # diagnostics and native writes to fd 1 now use the separate stderr pipe.
    with os.fdopen(os.dup(1), "w", encoding="utf-8", buffering=1) as protocol:
        os.dup2(2, 1)
        try:
            sys.exit(main(protocol))
        except BrokenPipeError:
            sys.exit(1)
        except Exception:
            traceback.print_exc()
            send(protocol, "bridge_error", kind="bridge_failed")
            sys.exit(1)
