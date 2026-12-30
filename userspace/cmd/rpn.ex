defmodule Stack do
  use GenServer

  def start do
    GenServer.start_link(__MODULE__, [])
  end

  def push(pid, item) do
    GenServer.cast(pid, {:push, item})
  end

  def pop(pid) do
    GenServer.call(pid, :pop)
  end

  def init(list) do
    {:ok, list}
  end

  def handle_cast({:push, item}, list) do
    new = [item | list]
    {:noreply, new}
  end

  def handle_call(:pop, _from, list) do
    [item | new] = list
    {:reply, item, new}
  end
end

defmodule Rpn do
  def main(args) do
    
  end
end
