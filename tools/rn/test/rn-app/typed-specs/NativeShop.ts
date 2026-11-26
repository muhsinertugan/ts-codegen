import type {TurboModule} from 'react-native';
import type {Order} from '../src/native-models/order';

export interface Spec extends TurboModule {
  echoOrder(order: Order): Order;
  fetchOrder(id: string): Promise<Order>;
  saveOrder(order: Order): Promise<void>;
  watchOrders(onOrder: (order: Order) => void, onDone?: () => void): void;
  lastOrder(): Order | undefined;
}
